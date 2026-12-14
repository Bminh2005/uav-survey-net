"""
Worker Thread xử lý kết nối mạng TCP v1 (Port 8080) cho Ứng dụng GCS Client (Thành viên 3).
Khớp 100% với Server C v1 (`server/docs/PROTOCOL.md`, `server/src/tcp_server.c`):
- Toàn bộ giao tiếp (xác thực Challenge-Response, SUBSCRIBE, TELEMETRY_PUSH 20Hz, lệnh điều khiển,
  CMD_ACK, PING/PONG, GET_STATUS, GET_HISTORY, EVENT, ERROR) đi qua 1 kết nối TCP trên luồng phụ (QThread).
- Không chặn Main UI Thread (chống UI Freeze).
"""

from __future__ import annotations

import queue
import select
import socket
import threading
import time
from typing import Dict, List, Optional

from PyQt6.QtCore import QThread, pyqtSignal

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
    EventPayload,
    GetHistoryPayload,
    HistoryResPayload,
    OpCode,
    SetModeValue,
    StatusResPayload,
    SubscribePayload,
    TelemetryPayload,
    WaypointItem,
    compute_auth_digest,
    derive_account_key,
    pack_message,
    recv_tcp_message,
)


class TcpClientWorker(QThread):
    """
    Luồng phụ quản lý toàn bộ kết nối TCP v1 tới Central Server (Port 8080):
    1. Bắt tay xác thực Challenge-Response:
       AUTH_CHALLENGE (0x01) -> tính SHA256(nonce || SHA256(salt || password))
       -> gửi AUTH_REQ (0x02, role=2) -> nhận AUTH_RES (0x03).
    2. Tự động đăng ký nhận luồng viễn trắc:
       SUBSCRIBE (0x22, uav_id=1, rate_hz=0) + hỏi GET_STATUS (0x40).
    3. Hứng luồng TELEMETRY_PUSH (0x21) qua TCP và theo dõi watchdog timeout 3s.
    4. Gửi các lệnh điều khiển (ARM, TAKEOFF, LAND, RTL, GOTO, WAYPOINT, SET_MODE) kèm `seq`,
       nhận CMD_ACK (0x17) đối chiếu `cmd_seq`, phản hồi PING (0x30) -> PONG (0x31) giữ nguyên `seq`,
       nhận EVENT (0x50), ERROR (0x7F), STATUS_RES (0x41) và HISTORY_RES (0x43 chunked).
    """

    auth_result = pyqtSignal(bool, str, str)        # (success, message, token_hex)
    connection_closed = pyqtSignal(str)             # (reason)
    telemetry_received = pyqtSignal(object)         # TelemetryPayload
    telemetry_timeout = pyqtSignal(bool)            # True khi mất telemetry > 3s, False khi có lại
    cmd_ack_received = pyqtSignal(object)           # CmdAckPayload
    status_received = pyqtSignal(object)            # StatusResPayload
    history_received = pyqtSignal(int, list)        # (status, List[TelemetryPayload])
    event_received = pyqtSignal(object)             # EventPayload
    error_received = pyqtSignal(object)             # ErrorPayload
    command_sent = pyqtSignal(str)                  # (log_message)
    log_message = pyqtSignal(str)                   # (general_log)

    def __init__(
        self,
        server_ip: str,
        tcp_port: int,
        device_id: str,
        password: str,
        salt_hex: str = DEFAULT_SALT_HEX,
        uav_id: int = 1,
        rate_hz: int = 0,
        connect_timeout: float = 5.0,
        telemetry_timeout_sec: float = 3.0,
        parent=None,
    ) -> None:
        super().__init__(parent)
        self.server_ip = server_ip.strip()
        self.tcp_port = int(tcp_port)
        self.device_id = device_id.strip()
        self.password = password
        self.salt_hex = salt_hex.strip()
        self.uav_id = int(uav_id)
        self.rate_hz = int(rate_hz)
        self.connect_timeout = connect_timeout
        self.telemetry_timeout_sec = telemetry_timeout_sec

        self._sock: Optional[socket.socket] = None
        self._running: bool = False
        self._subscribed: bool = False
        self._send_queue: "queue.Queue[tuple[bytes, str]]" = queue.Queue()
        self._seq_lock = threading.Lock()
        self._seq: int = 3  # 1=AUTH_REQ, 2=SUBSCRIBE, 3=GET_STATUS
        self._history_buffers: Dict[int, List[TelemetryPayload]] = {}

    def _next_seq(self) -> int:
        with self._seq_lock:
            self._seq = (self._seq + 1) & 0xFFFFFFFF
            if self._seq == 0:
                self._seq = 1
            return self._seq

    # ------------------------------------------------------------------
    # Các hàm gửi lệnh gọi từ Main UI Thread (Thread-safe qua Queue)
    # ------------------------------------------------------------------
    def send_arm(self) -> int:
        seq = self._next_seq()
        pkt = pack_message(OpCode.CMD_ARM, b"", seq=seq)
        self._send_queue.put((pkt, f"[TX -> TCP] CMD_ARM/DISARM (0x14) | seq={seq}"))
        return seq

    def send_takeoff(self) -> int:
        seq = self._next_seq()
        pkt = pack_message(OpCode.CMD_TAKEOFF, b"", seq=seq)
        self._send_queue.put((pkt, f"[TX -> TCP] CMD_TAKEOFF (0x10) | seq={seq}"))
        return seq

    def send_land(self) -> int:
        seq = self._next_seq()
        pkt = pack_message(OpCode.CMD_LAND, b"", seq=seq)
        self._send_queue.put((pkt, f"[TX -> TCP] CMD_LAND (0x11) | seq={seq}"))
        return seq

    def send_rtl(self) -> int:
        seq = self._next_seq()
        pkt = pack_message(OpCode.CMD_RTL, b"", seq=seq)
        self._send_queue.put((pkt, f"[TX -> TCP] CMD_RTL (0x12) | seq={seq}"))
        return seq

    def send_goto(self, lat_e7: int, lon_e7: int, alt_cm: int) -> int:
        seq = self._next_seq()
        payload = CmdGotoPayload(lat_e7=lat_e7, lon_e7=lon_e7, alt_cm=alt_cm).pack()
        pkt = pack_message(OpCode.CMD_GOTO, payload, seq=seq)
        desc = (
            f"[TX -> TCP] CMD_GOTO (0x13) | seq={seq} | "
            f"lat_e7={lat_e7}, lon_e7={lon_e7}, alt={alt_cm}cm"
        )
        self._send_queue.put((pkt, desc))
        return seq

    def send_waypoints(self, waypoints: List[WaypointItem]) -> int:
        seq = self._next_seq()
        payload = CmdWaypointPayload(waypoints=waypoints).pack()
        pkt = pack_message(OpCode.CMD_WAYPOINT, payload, seq=seq)
        desc = (
            f"[TX -> TCP] CMD_WAYPOINT (0x15) | seq={seq} | "
            f"Số điểm: {len(waypoints)} ({len(payload)}B)"
        )
        self._send_queue.put((pkt, desc))
        return seq

    def send_set_mode(self, mode: int) -> int:
        seq = self._next_seq()
        mode_enum = SetModeValue(mode)
        payload = CmdSetModePayload(mode=int(mode_enum)).pack()
        pkt = pack_message(OpCode.CMD_SET_MODE, payload, seq=seq)
        desc = f"[TX -> TCP] CMD_SET_MODE (0x16) | seq={seq} | mode={mode_enum.name}"
        self._send_queue.put((pkt, desc))
        return seq

    def send_subscribe(self, uav_id: int = 1, rate_hz: int = 0) -> int:
        seq = self._next_seq()
        payload = SubscribePayload(uav_id=uav_id, rate_hz=rate_hz).pack()
        pkt = pack_message(OpCode.SUBSCRIBE, payload, seq=seq)
        self._subscribed = True
        desc = f"[TX -> TCP] SUBSCRIBE (0x22) | seq={seq} | uav_id={uav_id}, rate={rate_hz}Hz"
        self._send_queue.put((pkt, desc))
        return seq

    def send_unsubscribe(self) -> int:
        seq = self._next_seq()
        pkt = pack_message(OpCode.UNSUBSCRIBE, b"", seq=seq)
        self._subscribed = False
        self._send_queue.put((pkt, f"[TX -> TCP] UNSUBSCRIBE (0x23) | seq={seq}"))
        return seq

    def send_get_status(self) -> int:
        seq = self._next_seq()
        pkt = pack_message(OpCode.GET_STATUS, b"", seq=seq)
        self._send_queue.put((pkt, f"[TX -> TCP] GET_STATUS (0x40) | seq={seq}"))
        return seq

    def send_get_history(self, from_ms: int, to_ms: int, max_samples: int = 64) -> int:
        seq = self._next_seq()
        payload = GetHistoryPayload(from_ms=from_ms, to_ms=to_ms, max_samples=max_samples).pack()
        pkt = pack_message(OpCode.GET_HISTORY, payload, seq=seq)
        desc = (
            f"[TX -> TCP] GET_HISTORY (0x42) | seq={seq} | "
            f"range=[{from_ms}..{to_ms}], max={max_samples}"
        )
        self._send_queue.put((pkt, desc))
        return seq

    def stop_worker(self) -> None:
        """Yêu cầu dừng vòng lặp Worker và đóng Socket an toàn."""
        self._running = False
        sock = self._sock
        if sock is not None:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    # ------------------------------------------------------------------
    # Vòng lặp chính trên Background Thread
    # ------------------------------------------------------------------
    def run(self) -> None:
        self._running = True
        self._history_buffers.clear()

        # Tính khóa tài khoản trước khi mở socket để báo lỗi ngay nếu salt không hợp lệ
        try:
            account_key = derive_account_key(self.password, self.salt_hex)
        except ValueError as exc:
            self.auth_result.emit(False, f"Salt/Key không hợp lệ: {exc}", "")
            return

        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.settimeout(self.connect_timeout)
        self._sock = sock

        try:
            self.log_message.emit(
                f"Đang kết nối TCP v1 tới {self.server_ip}:{self.tcp_port} (ID='{self.device_id}')..."
            )
            sock.connect((self.server_ip, self.tcp_port))

            # 1. Đợi Server gửi AUTH_CHALLENGE (0x01) chứa nonce[16]
            ch_hdr, ch_payload = recv_tcp_message(sock)
            if ch_hdr.msg_type != OpCode.AUTH_CHALLENGE:
                self.auth_result.emit(
                    False,
                    f"Kỳ vọng AUTH_CHALLENGE (0x01), nhận msg_type=0x{ch_hdr.msg_type:02X}",
                    "",
                )
                return
            challenge = AuthChallengePayload.unpack(ch_payload)
            self.log_message.emit(
                f"[RX <- TCP] AUTH_CHALLENGE (0x01) | nonce={challenge.nonce.hex()[:16]}..."
            )

            # 2. Tính digest = SHA256(nonce || SHA256(salt || password)) và gửi AUTH_REQ (0x02)
            digest = compute_auth_digest(challenge.nonce, account_key)
            auth_req = AuthReqPayload(
                role=ClientRole.USER,
                device_id=self.device_id,
                digest=digest,
            )
            req_pkt = pack_message(OpCode.AUTH_REQ, auth_req.pack(), seq=1)
            sock.sendall(req_pkt)
            self.log_message.emit(
                f"[TX -> TCP] AUTH_REQ (0x02) | role=USER | id='{self.device_id}'"
            )

            # 3. Đọc phản hồi AUTH_RES (0x03) hoặc ERROR (0x7F)
            res_hdr, res_payload = recv_tcp_message(sock)
            if res_hdr.msg_type == OpCode.ERROR:
                err = ErrorPayload.unpack(res_payload)
                self.auth_result.emit(
                    False,
                    f"Lỗi xác thực ({ErrorCode(err.status).name if err.status in ErrorCode._value2member_map_ else err.status}): {err.message}",
                    "",
                )
                return
            if res_hdr.msg_type != OpCode.AUTH_RES:
                self.auth_result.emit(
                    False,
                    f"Phản hồi không phải AUTH_RES (msg_type=0x{res_hdr.msg_type:02X})",
                    "",
                )
                return

            auth_res = AuthResPayload.unpack(res_payload)
            if auth_res.status != ErrorCode.OK:
                try:
                    err_label = ErrorCode(auth_res.status).label_vi()
                except ValueError:
                    err_label = f"Mã lỗi {auth_res.status}"
                self.auth_result.emit(False, err_label, "")
                return

            # Xác thực thành công -> Tự động SUBSCRIBE (0x22) và hỏi GET_STATUS (0x40)
            self.auth_result.emit(
                True,
                f"Đã kết nối Server v1 ({self.server_ip}:{self.tcp_port})",
                auth_res.token_hex,
            )

            sub_pkt = pack_message(
                OpCode.SUBSCRIBE,
                SubscribePayload(uav_id=self.uav_id, rate_hz=self.rate_hz).pack(),
                seq=2,
            )
            sock.sendall(sub_pkt)
            self._subscribed = True
            self.log_message.emit(
                f"[TX -> TCP] SUBSCRIBE (0x22) | uav_id={self.uav_id}, rate={self.rate_hz}Hz"
            )

            status_pkt = pack_message(OpCode.GET_STATUS, b"", seq=3)
            sock.sendall(status_pkt)

            # 4. Vòng lặp trao đổi TCP chính
            sock.settimeout(None)
            last_telem_time = time.monotonic()
            telem_timed_out = False

            while self._running:
                while not self._send_queue.empty():
                    packet, desc = self._send_queue.get_nowait()
                    sock.sendall(packet)
                    self.command_sent.emit(desc)

                readable, _, exceptional = select.select([sock], [], [sock], 0.05)
                if exceptional:
                    raise ConnectionError("Lỗi ngoại lệ trên kênh TCP")

                now = time.monotonic()
                if not readable:
                    if (
                        self._subscribed
                        and not telem_timed_out
                        and (now - last_telem_time) >= self.telemetry_timeout_sec
                    ):
                        telem_timed_out = True
                        self.telemetry_timeout.emit(True)
                    continue

                rx_hdr, rx_payload = recv_tcp_message(sock)
                msg_type = rx_hdr.msg_type

                if msg_type == OpCode.TELEMETRY_PUSH:
                    telem = TelemetryPayload.unpack(rx_payload)
                    last_telem_time = now
                    if telem_timed_out:
                        telem_timed_out = False
                        self.telemetry_timeout.emit(False)
                    self.telemetry_received.emit(telem)

                elif msg_type == OpCode.CMD_ACK:
                    ack = CmdAckPayload.unpack(rx_payload)
                    self.cmd_ack_received.emit(ack)

                elif msg_type == OpCode.PING:
                    # Bắt buộc copy seq của PING vào PONG theo server/docs/PROTOCOL.md
                    pong_pkt = pack_message(OpCode.PONG, b"", seq=rx_hdr.seq)
                    sock.sendall(pong_pkt)

                elif msg_type == OpCode.PONG:
                    pass

                elif msg_type == OpCode.STATUS_RES:
                    st = StatusResPayload.unpack(rx_payload)
                    if st.status == ErrorCode.OK:
                        last_telem_time = now
                        if telem_timed_out:
                            telem_timed_out = False
                            self.telemetry_timeout.emit(False)
                    self.status_received.emit(st)

                elif msg_type == OpCode.HISTORY_RES:
                    hist = HistoryResPayload.unpack(rx_payload)
                    buf = self._history_buffers.setdefault(rx_hdr.seq, [])
                    if hist.status != ErrorCode.OK:
                        self._history_buffers.pop(rx_hdr.seq, None)
                        self.history_received.emit(hist.status, [])
                    elif len(hist.samples) == 0:
                        # Chunk count == 0 đánh dấu kết thúc luồng lịch sử
                        collected = self._history_buffers.pop(rx_hdr.seq, [])
                        self.history_received.emit(ErrorCode.OK, collected)
                    else:
                        buf.extend(hist.samples)

                elif msg_type == OpCode.EVENT:
                    ev = EventPayload.unpack(rx_payload)
                    self.event_received.emit(ev)

                elif msg_type == OpCode.ERROR:
                    err = ErrorPayload.unpack(rx_payload)
                    self.error_received.emit(err)

                else:
                    self.log_message.emit(
                        f"[RX <- TCP] Khung lạ msg_type=0x{msg_type:02X}, seq={rx_hdr.seq}, len={len(rx_payload)}B"
                    )

        except Exception as exc:
            if self._running:
                self.connection_closed.emit(str(exc))
            else:
                self.connection_closed.emit("Đã ngắt kết nối.")
        finally:
            self._running = False
            self._subscribed = False
            try:
                sock.close()
            except OSError:
                pass
            self._sock = None
