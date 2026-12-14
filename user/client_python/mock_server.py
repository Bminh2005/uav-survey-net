"""
Giả lập Central Server v1 + UAV Flight Simulator để kiểm thử ứng dụng User Client (Thành viên 3)
trực tiếp trên Windows/macOS/Linux mà không cần dựng WSL/ESP32 thật.

Khớp 100% giao thức v1 (`server/docs/PROTOCOL.md`, `server/src/tcp_server.c`):
- Header cố định 12 bytes (`>HBBII`, `magic = 0xBEEF`, `version = 1`, `msg_type`, `seq`, `payload_len`).
- Xác thực Challenge-Response SHA-256:
    + Tài khoản demo mặc định giống `server/config/accounts.txt`:
      User ID = `operator`, Password = `user-demo`, Salt = `00112233445566778899aabbccddeeff`.
    + `key = SHA256(salt || password)`, `digest = SHA256(nonce || key)`.
    + Khóa kết nối nếu nhập sai quá 3 lần.
- Kênh TCP Fan-out: nhận `SUBSCRIBE (0x22)` và đẩy `TELEMETRY_PUSH (0x21)` 52 bytes ở tần số 20Hz.
- Mô phỏng UAV FSM (`DISARMED -> ARMED (HOLD) -> AUTO -> RTL 3 pha -> LANDED`),
  cảm biến môi trường (nhiệt độ, độ ẩm, áp suất, PM2.5, gió), `CMD_ACK (0x17)` khớp `seq`,
  ring buffer 4096 mẫu cho `GET_STATUS (0x40)` và `GET_HISTORY (0x42)` (chunk 64 + chunk cuối `count=0`),
  heartbeat `PING (0x30)` / `PONG (0x31)` và sự kiện `EVENT (0x50)` / `ERROR (0x7F)`.

Chạy độc lập:
    python mock_server.py
"""

from __future__ import annotations

import argparse
import collections
import math
import os
import select
import socket
import sys
import threading
import time
from dataclasses import dataclass, field
from typing import Deque, Dict, List, Optional, Tuple

from map_widget import CM_PER_E7_LAT
from protocol import (
    DEFAULT_SALT_HEX,
    AuthChallengePayload,
    AuthReqPayload,
    AuthResPayload,
    ClientRole,
    CmdAckPayload,
    CmdGotoPayload,
    CmdSetModePayload,
    CmdWaypointPayload,
    ErrorCode,
    ErrorPayload,
    EventCode,
    EventPayload,
    FlightMode,
    GetHistoryPayload,
    HistoryResPayload,
    OpCode,
    SetModeValue,
    StatusResPayload,
    SubscribePayload,
    TelemetryFlags,
    TelemetryPayload,
    WaypointItem,
    compute_auth_digest,
    derive_account_key,
    pack_message,
    recv_tcp_message,
)

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

RING_CAP = 4096


@dataclass
class _ClientConn:
    sock: socket.socket
    addr: tuple
    send_lock: threading.Lock = field(default_factory=threading.Lock)
    device_id: str = ""
    role: int = 0
    subscribed: bool = False
    rate_hz: int = 0
    last_push_mono: float = 0.0
    last_ping_seq: int = 0
    alive: bool = True

    def send_frame(self, msg_type: int, payload: bytes = b"", seq: int = 0) -> bool:
        pkt = pack_message(msg_type, payload, seq=seq)
        with self.send_lock:
            if not self.alive:
                return False
            try:
                self.sock.sendall(pkt)
                return True
            except OSError:
                self.alive = False
                return False


class MockCentralServer:
    """Mock Central Server v1 tích hợp bộ mô phỏng UAV 20Hz + cảm biến môi trường + Ring Buffer."""

    def __init__(
        self,
        host: str = "127.0.0.1",
        tcp_port: int = 8080,
        accounts: Optional[Dict[str, bytes]] = None,
        ping_interval: float = 2.0,
        enable_telemetry: bool = True,
    ) -> None:
        self.host = host
        self.tcp_port = tcp_port
        self.ping_interval = ping_interval
        self.enable_telemetry = enable_telemetry

        # Bảng tài khoản USER: id -> 32-byte key = SHA256(salt || password)
        if accounts is not None:
            self.accounts: Dict[str, bytes] = dict(accounts)
        else:
            self.accounts = {
                "operator": derive_account_key("user-demo", DEFAULT_SALT_HEX),
                "USER_01": derive_account_key("secret123", DEFAULT_SALT_HEX),
            }

        self._server_sock: Optional[socket.socket] = None
        self._running = False
        self._accept_thread: Optional[threading.Thread] = None
        self._sim_thread: Optional[threading.Thread] = None

        self.lock = threading.Lock()
        self._clients: List[_ClientConn] = []
        self._ring: Deque[TelemetryPayload] = collections.deque(maxlen=RING_CAP)
        self._telem_seq: int = 0
        self._ping_seq_counter: int = 1000

        # Trạng thái mô phỏng vật lý của UAV (đơn vị chuẩn v1)
        self.uav_lat_e7: int = 0
        self.uav_lon_e7: int = 0
        self.uav_alt_cm: float = 0.0
        self.uav_roll_cdeg: int = 0
        self.uav_pitch_cdeg: int = 0
        self.uav_yaw_cdeg: int = 0
        self.uav_speed_cms: int = 0
        self.uav_battery_mv: float = 12450.0  # 3S LiPo đầy ~12.45V (~93%)
        self.uav_mode: int = int(FlightMode.DISARMED)
        self.uav_flags: int = int(TelemetryFlags.GPS_FIX)
        self.uav_satellites: int = 12
        self.uav_rssi: int = -54

        # Mục tiêu điều khiển & Safe RTL 3 pha
        self.target_alt_cm: float = 0.0
        self.active_waypoints: List[WaypointItem] = []
        self._rtl_phase: int = 0  # 0=none, 1=climb, 2=return, 3=land
        self._rtl_safe_alt_cm: float = 15.0
        self._sim_tick: int = 0
        self._last_reported_flags: int = self.uav_flags

        # Lịch sử kiểm thử tự động (Assertions)
        self.authenticated_devices: List[str] = []
        self.received_commands: List[Tuple[int, int]] = []  # (opcode, seq)
        self.received_gotos: List[CmdGotoPayload] = []
        self.received_waypoints: List[List[WaypointItem]] = []
        self.pong_count: int = 0
        self.last_pong_seq: int = 0

    def start(self) -> int:
        self._server_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._server_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._server_sock.bind((self.host, self.tcp_port))
        self._server_sock.listen(16)
        self.tcp_port = self._server_sock.getsockname()[1]

        self._running = True
        self._accept_thread = threading.Thread(target=self._accept_loop, daemon=True)
        self._accept_thread.start()

        if self.enable_telemetry:
            self._sim_thread = threading.Thread(target=self._simulation_loop_20hz, daemon=True)
            self._sim_thread.start()

        print(
            f"[MockServer v1] Đang lắng nghe TCP tại {self.host}:{self.tcp_port} "
            f"(Header=12B, Magic=0xBEEF, Auth=SHA256 Challenge-Response, Fan-out TCP 20Hz)..."
        )
        print("[MockServer v1] Tài khoản demo: operator / user-demo (Salt mặc định 001122...eeff)")
        return self.tcp_port

    def stop(self) -> None:
        self._running = False
        if self._server_sock is not None:
            try:
                self._server_sock.close()
            except OSError:
                pass
            self._server_sock = None
        with self.lock:
            clients_copy = list(self._clients)
            self._clients.clear()
        for c in clients_copy:
            c.alive = False
            try:
                c.sock.close()
            except OSError:
                pass
        if self._accept_thread is not None:
            self._accept_thread.join(timeout=2.0)
            self._accept_thread = None
        if self._sim_thread is not None:
            self._sim_thread.join(timeout=2.0)
            self._sim_thread = None

    def broadcast_event(self, event_code: int, message: str) -> None:
        """Phát gói EVENT (0x50) tới tất cả User đã xác thực."""
        ev = EventPayload(
            event_code=int(event_code),
            timestamp_ms=int(time.time() * 1000),
            message=message,
        )
        payload = ev.pack()
        with self.lock:
            targets = [c for c in self._clients if c.alive and c.role == ClientRole.USER]
        for c in targets:
            c.send_frame(OpCode.EVENT, payload, seq=0)

    # ------------------------------------------------------------------
    # Mô phỏng chuyển động UAV 20Hz + cảm biến môi trường + TCP Fan-out
    # ------------------------------------------------------------------
    def _simulation_loop_20hz(self) -> None:
        dt = 0.05  # 50ms = 20Hz
        while self._running:
            time.sleep(dt)
            events_to_emit: List[Tuple[int, str]] = []
            with self.lock:
                self._step_physics(dt)
                self._sim_tick += 1
                self._telem_seq = (self._telem_seq + 1) & 0xFFFFFFFF or 1
                seq = self._telem_seq

                # Sinh dữ liệu cảm biến môi trường biến thiên tự nhiên theo độ cao và thời gian
                t_sec = self._sim_tick * dt
                temp_cdeg = int(round(2650 - self.uav_alt_cm * 0.05 + 15 * math.sin(t_sec * 0.2)))
                hum_cpct = int(round(6200 + 80 * math.cos(t_sec * 0.15)))
                press_x10 = int(round(10132 - self.uav_alt_cm * 0.012))
                pm25 = max(5, int(round(18 + 3 * math.sin(t_sec * 0.3))))
                wind_cm_s = max(20, int(round(110 + 35 * math.sin(t_sec * 0.4))))

                sample = TelemetryPayload(
                    timestamp_ms=int(time.time() * 1000),
                    lat_e7=self.uav_lat_e7,
                    lon_e7=self.uav_lon_e7,
                    alt_cm=int(round(self.uav_alt_cm)),
                    roll_cdeg=self.uav_roll_cdeg,
                    pitch_cdeg=self.uav_pitch_cdeg,
                    yaw_cdeg=self.uav_yaw_cdeg,
                    heading_cdeg=self.uav_yaw_cdeg,
                    ground_speed_cm_s=self.uav_speed_cms,
                    battery_mv=int(round(self.uav_battery_mv)),
                    flight_mode=self.uav_mode,
                    flags=self.uav_flags,
                    satellites=self.uav_satellites,
                    rssi=self.uav_rssi,
                    temp_cdeg=temp_cdeg,
                    humidity_cpct=max(0, min(10000, hum_cpct)),
                    pressure_x10hpa=max(8000, press_x10),
                    pm25_ugm3=pm25,
                    wind_cm_s=wind_cm_s,
                )
                self._ring.append(sample)

                if (self.uav_flags & TelemetryFlags.LOW_BATTERY) and not (
                    self._last_reported_flags & TelemetryFlags.LOW_BATTERY
                ):
                    events_to_emit.append((EventCode.LOW_BATTERY, "LOW_BATTERY"))
                if (self.uav_flags & TelemetryFlags.RTL_ACTIVE) and not (
                    self._last_reported_flags & TelemetryFlags.RTL_ACTIVE
                ):
                    events_to_emit.append((EventCode.RTL_ACTIVE, "RTL_ACTIVE"))
                self._last_reported_flags = self.uav_flags

                now_mono = time.monotonic()
                sub_clients = [c for c in self._clients if c.alive and c.role == ClientRole.USER and c.subscribed]

            payload_bytes = sample.pack()
            for c in sub_clients:
                if c.rate_hz > 0 and (now_mono - c.last_push_mono) < (1.0 / c.rate_hz):
                    continue
                if c.send_frame(OpCode.TELEMETRY_PUSH, payload_bytes, seq=seq):
                    c.last_push_mono = now_mono

            for ev_code, ev_msg in events_to_emit:
                self.broadcast_event(ev_code, ev_msg)

    def _step_physics(self, dt: float) -> None:
        """Nội suy vị trí (lat_e7, lon_e7, alt_cm) ở 20Hz và xử lý Safe RTL 3 pha."""
        is_armed = bool(self.uav_flags & TelemetryFlags.ARMED)
        if is_armed and (self.uav_alt_cm > 5.0 or self.active_waypoints):
            self.uav_battery_mv = max(10600.0, self.uav_battery_mv - 1.5 * dt)
            if self.uav_battery_mv < 10920.0:
                self.uav_flags |= TelemetryFlags.LOW_BATTERY

        # Xử lý Safe RTL 3 pha: 1=CLIMB -> 2=RETURN -> 3=LAND
        if self._rtl_phase == 1:
            self.target_alt_cm = self._rtl_safe_alt_cm
            if self.uav_alt_cm >= self._rtl_safe_alt_cm - 1.0:
                self._rtl_phase = 2
                self.active_waypoints = [
                    WaypointItem(lat_e7=0, lon_e7=0, alt_cm=int(round(self._rtl_safe_alt_cm)))
                ]
        elif self._rtl_phase == 2 and not self.active_waypoints:
            self._rtl_phase = 3
            self.target_alt_cm = 0.0

        # 1. Nội suy độ cao (tốc độ 20 cm/s phù hợp thang đo 10~15 cm)
        alt_diff = self.target_alt_cm - self.uav_alt_cm
        max_climb_step = 20.0 * dt
        if abs(alt_diff) <= max_climb_step:
            self.uav_alt_cm = self.target_alt_cm
        else:
            self.uav_alt_cm += math.copysign(max_climb_step, alt_diff)

        # Kiểm tra chạm đất sau lệnh LAND hoặc RTL pha 3
        if self.target_alt_cm <= 0.0 and self.uav_alt_cm <= 1.0 and not self.active_waypoints:
            self.uav_alt_cm = 0.0
            self.uav_speed_cms = 0
            self.uav_pitch_cdeg = 0
            self.uav_roll_cdeg = 0
            if self.uav_mode in (FlightMode.LAND, FlightMode.RTL) or self._rtl_phase == 3:
                self.uav_mode = int(FlightMode.LANDED)
                self._rtl_phase = 0
            return

        # 2. Nội suy vị trí ngang tiến về điểm đầu hàng đợi (tốc độ 10 cm/s để quan sát rõ bước 1~5 cm)
        if self.active_waypoints and self._rtl_phase != 1:
            wp = self.active_waypoints[0]
            self.target_alt_cm = float(wp.alt_cm)

            dx_cm = (wp.lon_e7 - self.uav_lon_e7) * CM_PER_E7_LAT
            dy_cm = (wp.lat_e7 - self.uav_lat_e7) * CM_PER_E7_LAT
            dist_cm = math.hypot(dx_cm, dy_cm)

            speed_cms = 10.0
            step_cm = speed_cms * dt

            if dist_cm <= step_cm or dist_cm < 0.5:
                self.uav_lat_e7 = wp.lat_e7
                self.uav_lon_e7 = wp.lon_e7
                self.active_waypoints.pop(0)
                if not self.active_waypoints:
                    self.uav_speed_cms = 0
                    self.uav_pitch_cdeg = 0
                    self.uav_roll_cdeg = 0
                    if self._rtl_phase == 2:
                        self._rtl_phase = 3
                        self.target_alt_cm = 0.0
            else:
                heading_deg = (math.degrees(math.atan2(dx_cm, dy_cm)) + 360.0) % 360.0
                self.uav_yaw_cdeg = int(round(heading_deg * 100.0)) % 36000
                self.uav_speed_cms = int(round(speed_cms))
                self.uav_pitch_cdeg = -400
                self.uav_roll_cdeg = int(round(150 * math.sin(time.monotonic() * 2.0)))

                ux = dx_cm / dist_cm
                uy = dy_cm / dist_cm
                d_lon_e7 = int(round((ux * step_cm) / CM_PER_E7_LAT))
                d_lat_e7 = int(round((uy * step_cm) / CM_PER_E7_LAT))
                # Đảm bảo luôn tiến ít nhất 1 đơn vị e7 trên trục chính khi còn khoảng cách
                if d_lon_e7 == 0 and abs(wp.lon_e7 - self.uav_lon_e7) > 0:
                    d_lon_e7 = 1 if wp.lon_e7 > self.uav_lon_e7 else -1
                if d_lat_e7 == 0 and abs(wp.lat_e7 - self.uav_lat_e7) > 0:
                    d_lat_e7 = 1 if wp.lat_e7 > self.uav_lat_e7 else -1
                self.uav_lon_e7 += d_lon_e7
                self.uav_lat_e7 += d_lat_e7
        else:
            self.uav_speed_cms = int(round(abs(alt_diff) / dt)) if abs(alt_diff) > 1.0 else 0
            self.uav_pitch_cdeg = 0
            self.uav_roll_cdeg = 0

    # ------------------------------------------------------------------
    # Xử lý kết nối TCP v1
    # ------------------------------------------------------------------
    def _accept_loop(self) -> None:
        while self._running and self._server_sock is not None:
            try:
                readable, _, _ = select.select([self._server_sock], [], [], 0.2)
                if not readable:
                    continue
                client_sock, addr = self._server_sock.accept()
                conn = _ClientConn(sock=client_sock, addr=addr)
                with self.lock:
                    self._clients.append(conn)
                t = threading.Thread(target=self._handle_client, args=(conn,), daemon=True)
                t.start()
            except OSError:
                break

    def _send_error(self, conn: _ClientConn, seq: int, code: ErrorCode, msg: str) -> None:
        conn.send_frame(OpCode.ERROR, ErrorPayload(status=int(code), message=msg).pack(), seq=seq)

    def _send_ack(self, conn: _ClientConn, seq: int, cmd_type: int, status: ErrorCode) -> None:
        ack = CmdAckPayload(status=int(status), cmd_type=cmd_type, cmd_seq=seq).pack()
        conn.send_frame(OpCode.CMD_ACK, ack, seq=seq)

    def _handle_client(self, conn: _ClientConn) -> None:
        print(f"[MockServer v1] Kết nối TCP mới từ {conn.addr}")
        nonce = os.urandom(16)
        auth_failures = 0
        last_ping_time = time.monotonic()

        try:
            # 1. Gửi AUTH_CHALLENGE (0x01) ngay khi accept
            if not conn.send_frame(OpCode.AUTH_CHALLENGE, AuthChallengePayload(nonce=nonce).pack(), seq=0):
                return

            while self._running and conn.alive:
                readable, _, _ = select.select([conn.sock], [], [], 0.05)

                # Gửi PING (0x30) định kỳ sau khi xác thực
                now = time.monotonic()
                if conn.role != 0 and self.ping_interval > 0 and (now - last_ping_time) >= self.ping_interval:
                    with self.lock:
                        self._ping_seq_counter += 1
                        p_seq = self._ping_seq_counter
                    conn.last_ping_seq = p_seq
                    conn.send_frame(OpCode.PING, b"", seq=p_seq)
                    last_ping_time = now

                if not readable:
                    continue

                header, payload = recv_tcp_message(conn.sock)
                msg_type = header.msg_type
                seq = header.seq

                # Chưa xác thực -> chỉ chấp nhận AUTH_REQ (0x02)
                if conn.role == 0:
                    if msg_type != OpCode.AUTH_REQ:
                        self._send_error(conn, seq, ErrorCode.ERR_NOT_AUTH, "authenticate first")
                        continue
                    try:
                        req = AuthReqPayload.unpack(payload)
                    except ValueError as exc:
                        self._send_error(conn, seq, ErrorCode.ERR_BAD_FRAME, str(exc))
                        continue

                    expected_key = self.accounts.get(req.device_id)
                    valid = (
                        req.role == ClientRole.USER
                        and expected_key is not None
                        and compute_auth_digest(nonce, expected_key) == req.digest
                    )
                    if valid:
                        token = os.urandom(16)
                        conn.role = req.role
                        conn.device_id = req.device_id
                        with self.lock:
                            self.authenticated_devices.append(req.device_id)
                        res_bytes = AuthResPayload(status=ErrorCode.OK, session_token=token).pack()
                        conn.send_frame(OpCode.AUTH_RES, res_bytes, seq=seq)
                        print(f"[MockServer v1] Xác thực THÀNH CÔNG cho USER '{req.device_id}'")
                    else:
                        auth_failures += 1
                        res_bytes = AuthResPayload(status=ErrorCode.ERR_AUTH).pack()
                        conn.send_frame(OpCode.AUTH_RES, res_bytes, seq=seq)
                        print(f"[MockServer v1] Xác thực THẤT BẠI cho '{req.device_id}' (lần {auth_failures}/3)")
                        if auth_failures >= 3:
                            break
                    continue

                # Đã xác thực -> xử lý các OpCode v1
                if msg_type == OpCode.PING:
                    conn.send_frame(OpCode.PONG, b"", seq=seq)

                elif msg_type == OpCode.PONG:
                    if seq != 0 and seq == conn.last_ping_seq:
                        with self.lock:
                            self.pong_count += 1
                            self.last_pong_seq = seq

                elif msg_type == OpCode.SUBSCRIBE:
                    try:
                        sub = SubscribePayload.unpack(payload)
                        if sub.uav_id != 1 or not (0 <= sub.rate_hz <= 20):
                            raise ValueError("uav_id=1 rate=0..20")
                    except ValueError as exc:
                        self._send_error(conn, seq, ErrorCode.ERR_BAD_FRAME, str(exc))
                        continue
                    conn.subscribed = True
                    conn.rate_hz = sub.rate_hz
                    conn.last_push_mono = 0.0
                    print(f"[MockServer v1] '{conn.device_id}' SUBSCRIBE (uav_id={sub.uav_id}, rate={sub.rate_hz}Hz)")

                elif msg_type == OpCode.UNSUBSCRIBE:
                    conn.subscribed = False

                elif msg_type == OpCode.GET_STATUS:
                    with self.lock:
                        if self._ring:
                            latest = self._ring[-1]
                            st = StatusResPayload(status=ErrorCode.OK, telemetry=latest, mode=latest.flight_mode)
                        else:
                            st = StatusResPayload(
                                status=ErrorCode.OK,
                                telemetry=TelemetryPayload(flight_mode=self.uav_mode, flags=self.uav_flags),
                                mode=self.uav_mode,
                            )
                    conn.send_frame(OpCode.STATUS_RES, st.pack(), seq=seq)

                elif msg_type == OpCode.GET_HISTORY:
                    try:
                        req_h = GetHistoryPayload.unpack(payload)
                    except ValueError as exc:
                        self._send_error(conn, seq, ErrorCode.ERR_BAD_FRAME, str(exc))
                        continue
                    with self.lock:
                        matched = [
                            s for s in self._ring if req_h.from_ms <= s.timestamp_ms <= req_h.to_ms
                        ][: min(req_h.max_samples, RING_CAP)]
                    for i in range(0, len(matched), 64):
                        chunk = matched[i : i + 64]
                        conn.send_frame(
                            OpCode.HISTORY_RES,
                            HistoryResPayload(status=ErrorCode.OK, samples=chunk).pack(),
                            seq=seq,
                        )
                    # Chunk cuối cùng count = 0 đánh dấu kết thúc
                    conn.send_frame(
                        OpCode.HISTORY_RES,
                        HistoryResPayload(status=ErrorCode.OK, samples=[]).pack(),
                        seq=seq,
                    )

                elif msg_type == OpCode.CMD_ARM:
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        is_armed = bool(self.uav_flags & TelemetryFlags.ARMED)
                        if not is_armed or self.uav_mode == FlightMode.LANDED:
                            self.uav_flags |= TelemetryFlags.ARMED
                            self.uav_flags &= ~TelemetryFlags.RTL_ACTIVE
                            self._rtl_phase = 0
                            self.uav_mode = int(FlightMode.HOLD)
                            ack_status = ErrorCode.OK
                            print("[MockServer v1] CMD_ARM -> ARMED (Sẵn sàng cất cánh)")
                        elif self.uav_alt_cm <= 1.0:
                            self.uav_flags &= ~TelemetryFlags.ARMED
                            self.uav_mode = int(FlightMode.DISARMED)
                            ack_status = ErrorCode.OK
                            print("[MockServer v1] CMD_ARM -> DISARMED")
                        else:
                            ack_status = ErrorCode.ERR_BUSY
                            print("[MockServer v1] Từ chối DISARM khi UAV đang trên không!")
                    self._send_ack(conn, seq, msg_type, ack_status)

                elif msg_type == OpCode.CMD_TAKEOFF:
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        if (self.uav_flags & TelemetryFlags.RTL_ACTIVE) or not (self.uav_flags & TelemetryFlags.ARMED):
                            ack_status = ErrorCode.ERR_BUSY
                        else:
                            self.uav_mode = int(FlightMode.AUTO)
                            self.target_alt_cm = max(10.0, self.target_alt_cm)
                            ack_status = ErrorCode.OK
                            print("[MockServer v1] CMD_TAKEOFF -> Cất cánh lên 10 cm!")
                    self._send_ack(conn, seq, msg_type, ack_status)

                elif msg_type == OpCode.CMD_LAND:
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        if self.uav_flags & TelemetryFlags.RTL_ACTIVE:
                            ack_status = ErrorCode.ERR_BUSY
                        else:
                            self.active_waypoints.clear()
                            self.target_alt_cm = 0.0
                            self.uav_mode = int(FlightMode.LAND)
                            ack_status = ErrorCode.OK
                            print("[MockServer v1] CMD_LAND -> Đang hạ cánh!")
                    self._send_ack(conn, seq, msg_type, ack_status)

                elif msg_type == OpCode.CMD_RTL:
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        self.uav_flags |= TelemetryFlags.RTL_ACTIVE
                        self.uav_mode = int(FlightMode.RTL)
                        self.active_waypoints.clear()
                        self._rtl_safe_alt_cm = max(15.0, self.uav_alt_cm)
                        self._rtl_phase = 1
                        ack_status = ErrorCode.OK
                        print("[MockServer v1] CMD_RTL -> Kích hoạt SAFE RTL 3 pha về HOME (0,0)!")
                    self._send_ack(conn, seq, msg_type, ack_status)

                elif msg_type == OpCode.CMD_GOTO:
                    try:
                        goto = CmdGotoPayload.unpack(payload)
                    except ValueError as exc:
                        self._send_error(conn, seq, ErrorCode.ERR_BAD_FRAME, str(exc))
                        continue
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        self.received_gotos.append(goto)
                        if (self.uav_flags & TelemetryFlags.RTL_ACTIVE) or not (self.uav_flags & TelemetryFlags.ARMED):
                            ack_status = ErrorCode.ERR_BUSY
                        else:
                            self.active_waypoints = [
                                WaypointItem(lat_e7=goto.lat_e7, lon_e7=goto.lon_e7, alt_cm=goto.alt_cm)
                            ]
                            self.target_alt_cm = float(goto.alt_cm)
                            self.uav_mode = int(FlightMode.AUTO)
                            ack_status = ErrorCode.OK
                            print(
                                f"[MockServer v1] CMD_GOTO -> lat_e7={goto.lat_e7}, "
                                f"lon_e7={goto.lon_e7}, alt={goto.alt_cm}cm"
                            )
                    self._send_ack(conn, seq, msg_type, ack_status)

                elif msg_type == OpCode.CMD_WAYPOINT:
                    try:
                        wp_cmd = CmdWaypointPayload.unpack(payload)
                    except ValueError as exc:
                        self._send_error(conn, seq, ErrorCode.ERR_BAD_FRAME, str(exc))
                        continue
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        self.received_waypoints.append(wp_cmd.waypoints)
                        if (self.uav_flags & TelemetryFlags.RTL_ACTIVE) or not (self.uav_flags & TelemetryFlags.ARMED):
                            ack_status = ErrorCode.ERR_BUSY
                        else:
                            self.active_waypoints = list(wp_cmd.waypoints)
                            self.target_alt_cm = float(wp_cmd.waypoints[0].alt_cm)
                            self.uav_mode = int(FlightMode.AUTO)
                            ack_status = ErrorCode.OK
                            print(f"[MockServer v1] CMD_WAYPOINT ({len(wp_cmd.waypoints)} điểm)")
                    self._send_ack(conn, seq, msg_type, ack_status)

                elif msg_type == OpCode.CMD_SET_MODE:
                    try:
                        m_cmd = CmdSetModePayload.unpack(payload)
                    except ValueError as exc:
                        self._send_error(conn, seq, ErrorCode.ERR_BAD_FRAME, str(exc))
                        continue
                    mode_map = {
                        SetModeValue.AUTO: FlightMode.AUTO,
                        SetModeValue.HOLD: FlightMode.HOLD,
                        SetModeValue.MANUAL: FlightMode.MANUAL,
                    }
                    with self.lock:
                        self.received_commands.append((msg_type, seq))
                        if self.uav_flags & TelemetryFlags.RTL_ACTIVE:
                            ack_status = ErrorCode.ERR_BUSY
                        else:
                            self.uav_mode = int(mode_map[SetModeValue(m_cmd.mode)])
                            ack_status = ErrorCode.OK
                            print(f"[MockServer v1] CMD_SET_MODE -> {SetModeValue(m_cmd.mode).name}")
                    self._send_ack(conn, seq, msg_type, ack_status)

                else:
                    self._send_error(conn, seq, ErrorCode.ERR_UNKNOWN_TYPE, f"unknown opcode 0x{msg_type:02X}")

        except ConnectionError:
            print(f"[MockServer v1] Client {conn.addr} đã đóng kết nối.")
        except Exception as exc:
            print(f"[MockServer v1] Lỗi xử lý Client {conn.addr}: {exc}")
        finally:
            conn.alive = False
            try:
                conn.sock.close()
            except OSError:
                pass
            with self.lock:
                if conn in self._clients:
                    self._clients.remove(conn)


def main() -> None:
    parser = argparse.ArgumentParser(description="Mock Central Server v1 & UAV Simulator (Đề tài 11)")
    parser.add_argument("--host", default="127.0.0.1", help="Địa chỉ IP lắng nghe (mặc định: 127.0.0.1)")
    parser.add_argument("--tcp-port", type=int, default=8080, help="Cổng TCP (mặc định: 8080)")
    args = parser.parse_args()

    server = MockCentralServer(host=args.host, tcp_port=args.tcp_port)
    server.start()
    print("[MockServer v1] Nhấn Ctrl+C để dừng Server.")
    try:
        while True:
            time.sleep(0.5)
    except KeyboardInterrupt:
        print("\n[MockServer v1] Đang dừng...")
        server.stop()


if __name__ == "__main__":
    main()
