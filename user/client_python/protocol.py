"""
Định nghĩa giao thức nhị phân v1 (Binary Protocol v1) cho Hệ thống Điều khiển UAV (Đề tài 11).
Khớp 100% với tài liệu thiết kế chi tiết (`Thiet_ke_BTL_De11_Dieu_khien_thiet_bi_bay.pdf`)
và mã nguồn Server C v1 (`server/include/protocol.h`, `server/docs/PROTOCOL.md`):

- Byte-Order: Big-Endian (Network Byte Order `>`) cho mọi trường số; số có dấu dùng bù hai.
- Không dùng `float`/`double` trên đường truyền (dùng số nguyên fixed-point: `lat_e7`, `lon_e7`, `alt_cm`, `cdeg`, `cm_s`, `battery_mv`).
- Header cố định 12 bytes (`>HBBII`):
    uint16_t magic       = 0xBEEF
    uint8_t  version     = 0x01
    uint8_t  msg_type    = OpCode
    uint32_t seq         = Số thứ tự khung (request/ACK matching & phát hiện mất gói UDP)
    uint32_t payload_len = Chiều dài Payload đi sau (0 .. 65535)
"""

from __future__ import annotations

import hashlib
import socket
import struct
from dataclasses import dataclass, field
from enum import IntEnum, IntFlag
from typing import List, Tuple

# Hằng số khung truyền v1
MAGIC_WORD: int = 0xBEEF
PROTO_VERSION: int = 0x01
HEADER_FORMAT: str = ">HBBII"
HEADER_SIZE: int = struct.calcsize(HEADER_FORMAT)  # 12 bytes
MAX_PAYLOAD: int = 65535
MAX_WAYPOINTS: int = 50
TELEMETRY_SIZE: int = 52
DEFAULT_SALT_HEX: str = "00112233445566778899aabbccddeeff"


class OpCode(IntEnum):
    """Bảng mã lệnh v1 (msg_type trong Header 12 bytes)."""
    AUTH_CHALLENGE = 0x01  # S -> C: nonce[16]
    AUTH_REQ = 0x02        # C -> S: role(1) | id_len(1) | id | digest[32]
    AUTH_RES = 0x03        # S -> C: status(2) | [token[16]]

    CMD_TAKEOFF = 0x10     # U -> S -> UAV: rỗng
    CMD_LAND = 0x11        # U -> S -> UAV: rỗng
    CMD_RTL = 0x12         # U -> S -> UAV: rỗng
    CMD_GOTO = 0x13        # U -> S -> UAV: lat_e7(4) | lon_e7(4) | alt_cm(4)
    CMD_ARM = 0x14         # U -> S -> UAV: rỗng (toggle ARM/DISARM)
    CMD_WAYPOINT = 0x15    # U -> S -> UAV: count(2) | waypoint[count] (20B/điểm)
    CMD_SET_MODE = 0x16    # U -> S -> UAV: mode(1) (0=AUTO, 1=HOLD, 2=MANUAL)
    CMD_ACK = 0x17         # UAV -> S -> U: status(2) | cmd_type(1) | cmd_seq(4)

    TELEMETRY = 0x20       # UAV -> S (UDP :8081): token[16] | telemetry[52]
    TELEMETRY_PUSH = 0x21  # S -> U (TCP :8080): telemetry[52]
    SUBSCRIBE = 0x22       # U -> S (TCP): uav_id(4) | rate_hz(1)
    UNSUBSCRIBE = 0x23     # U -> S (TCP): rỗng

    PING = 0x30            # S -> C / C -> S: rỗng
    PONG = 0x31            # Phản hồi heartbeat: rỗng, copy seq của PING

    GET_STATUS = 0x40      # U -> S: rỗng
    STATUS_RES = 0x41      # S -> U: status(2) | telemetry[52] | mode(1)
    GET_HISTORY = 0x42     # U -> S: from_ms(8) | to_ms(8) | max_samples(4)
    HISTORY_RES = 0x43     # S -> U: status(2) | count(2) | telemetry[count] (chunk cuối count=0)

    EVENT = 0x50           # S -> U: event_code(2) | server_unix_ms(8) | msg_len(1) | ASCII[]
    ERROR = 0x7F           # S -> C: status(2) | msg_len(1) | ASCII[]


class ErrorCode(IntEnum):
    """Bảng mã lỗi status (uint16 BE) theo §7.1 và server/include/protocol.h."""
    OK = 0
    ERR_AUTH = 1
    ERR_NOT_AUTH = 2
    ERR_UNAUTHORIZED = 3
    ERR_BAD_MAGIC = 4
    ERR_BAD_VERSION = 5
    ERR_PAYLOAD_TOO_BIG = 6
    ERR_BAD_FRAME = 7
    ERR_UNKNOWN_TYPE = 8
    ERR_WAYPOINT_COUNT = 9
    ERR_INVALID_COORD = 10
    ERR_UAV_OFFLINE = 11
    ERR_BUSY = 12
    ERR_INTERNAL = 13

    def label_vi(self) -> str:
        labels = {
            ErrorCode.OK: "OK (Thành công)",
            ErrorCode.ERR_AUTH: "ERR_AUTH (Sai tài khoản/mật khẩu hoặc UAV đã tồn tại)",
            ErrorCode.ERR_NOT_AUTH: "ERR_NOT_AUTH (Chưa xác thực)",
            ErrorCode.ERR_UNAUTHORIZED: "ERR_UNAUTHORIZED (Sai quyền/Role)",
            ErrorCode.ERR_BAD_MAGIC: "ERR_BAD_MAGIC (Sai chữ ký 0xBEEF)",
            ErrorCode.ERR_BAD_VERSION: "ERR_BAD_VERSION (Sai phiên bản giao thức)",
            ErrorCode.ERR_PAYLOAD_TOO_BIG: "ERR_PAYLOAD_TOO_BIG (Payload vượt 65535B)",
            ErrorCode.ERR_BAD_FRAME: "ERR_BAD_FRAME (Khung tin sai định dạng)",
            ErrorCode.ERR_UNKNOWN_TYPE: "ERR_UNKNOWN_TYPE (Mã lệnh không hỗ trợ)",
            ErrorCode.ERR_WAYPOINT_COUNT: "ERR_WAYPOINT_COUNT (Số điểm Waypoint phải 1..50)",
            ErrorCode.ERR_INVALID_COORD: "ERR_INVALID_COORD (Tọa độ/độ cao ngoài miền hợp lệ)",
            ErrorCode.ERR_UAV_OFFLINE: "ERR_UAV_OFFLINE (UAV chưa kết nối/mất kết nối)",
            ErrorCode.ERR_BUSY: "ERR_BUSY (UAV bận / đang AUTO-RTL / hết hạn ACK)",
            ErrorCode.ERR_INTERNAL: "ERR_INTERNAL (Lỗi nội bộ Server)",
        }
        return labels.get(self, f"ERR({int(self)})")


class ClientRole(IntEnum):
    """Vai trò thiết bị khi xác thực AUTH_REQ."""
    UAV = 1
    USER = 2


class SetModeValue(IntEnum):
    """Giá trị mode gửi trong CMD_SET_MODE (0x16)."""
    AUTO = 0
    HOLD = 1
    MANUAL = 2


class FlightMode(IntEnum):
    """Chế độ bay trong TELEMETRY (0x20 / 0x21) theo server/docs/PROTOCOL.md."""
    DISARMED = 0
    AUTO = 1
    HOLD = 2
    RTL = 3
    LAND = 4
    MANUAL = 5
    LANDED = 6

    def label_vi(self) -> str:
        labels = {
            FlightMode.DISARMED: "0: DISARMED (Chưa ARM động cơ)",
            FlightMode.AUTO: "1: AUTO (Bay tự động / Mission)",
            FlightMode.HOLD: "2: HOLD (Giữ vị trí / Sẵn sàng)",
            FlightMode.RTL: "3: RTL (Đang bay về trạm gốc)",
            FlightMode.LAND: "4: LAND (Đang hạ cánh)",
            FlightMode.MANUAL: "5: MANUAL (Điều khiển thủ công)",
            FlightMode.LANDED: "6: LANDED (Đã hạ cánh)",
        }
        return labels.get(self, f"{int(self)}: UNKNOWN")


class TelemetryFlags(IntFlag):
    """Cờ trạng thái trong byte flags (offset 33 của Telemetry 52B)."""
    NONE = 0x00
    ARMED = 0x01
    GPS_FIX = 0x02
    RTL_ACTIVE = 0x04
    LOW_BATTERY = 0x08
    LOCAL_POS = 0x10


class EventCode(IntEnum):
    """Mã sự kiện bất đồng bộ trong gói EVENT (0x50)."""
    UAV_OFFLINE = 1
    UAV_ONLINE = 2
    LOW_BATTERY = 3
    RTL_ACTIVE = 4
    TELEMETRY_STALE = 5

    def label_vi(self) -> str:
        labels = {
            EventCode.UAV_OFFLINE: "UAV_OFFLINE (UAV mất kết nối)",
            EventCode.UAV_ONLINE: "UAV_ONLINE (UAV đã trực tuyến)",
            EventCode.LOW_BATTERY: "LOW_BATTERY (Cảnh báo pin yếu)",
            EventCode.RTL_ACTIVE: "RTL_ACTIVE (Kích hoạt Safe RTL)",
            EventCode.TELEMETRY_STALE: "TELEMETRY_STALE (Mất tín hiệu Telemetry)",
        }
        return labels.get(self, f"EVENT({int(self)})")


def derive_account_key(password: str, salt_hex: str = DEFAULT_SALT_HEX) -> bytes:
    """
    Tính khóa tài khoản 32 bytes đúng theo server/docs/PROTOCOL.md & server/config/accounts.txt:
        key = SHA256(salt || password)
    Nếu `salt_hex` rỗng và `password` là chuỗi hex 64 ký tự (32 bytes), dùng trực tiếp làm `key`.
    """
    cleaned_salt = salt_hex.strip()
    if not cleaned_salt and len(password) == 64:
        try:
            return bytes.fromhex(password)
        except ValueError:
            pass
    salt = bytes.fromhex(cleaned_salt)
    if len(salt) != 16:
        raise ValueError(f"Salt phải đúng 16 bytes (32 ký tự hex), nhận được {len(salt)} bytes")
    return hashlib.sha256(salt + password.encode("utf-8")).digest()


def compute_auth_digest(nonce: bytes, key: bytes) -> bytes:
    """
    Tính digest 32 bytes gửi trong AUTH_REQ (0x02):
        digest = SHA256(nonce[16] || key[32])
    """
    if len(nonce) != 16:
        raise ValueError(f"Nonce phải đúng 16 bytes, nhận được {len(nonce)} bytes")
    if len(key) != 32:
        raise ValueError(f"Key phải đúng 32 bytes, nhận được {len(key)} bytes")
    return hashlib.sha256(nonce + key).digest()


@dataclass
class MessageHeader:
    """
    Header cố định 12 bytes (`>HBBII`):
        uint16_t magic;       // 0xBEEF
        uint8_t  version;     // 0x01
        uint8_t  msg_type;    // OpCode
        uint32_t seq;         // Số thứ tự
        uint32_t payload_len; // Độ dài Payload (<= 65535)
    """
    msg_type: int
    seq: int = 0
    payload_len: int = 0
    version: int = PROTO_VERSION
    magic: int = MAGIC_WORD

    FORMAT = HEADER_FORMAT
    SIZE = HEADER_SIZE

    def pack(self) -> bytes:
        if self.payload_len < 0 or self.payload_len > MAX_PAYLOAD:
            raise ValueError(f"payload_len vượt giới hạn MAX_PAYLOAD ({MAX_PAYLOAD}): {self.payload_len}")
        return struct.pack(
            self.FORMAT,
            self.magic & 0xFFFF,
            self.version & 0xFF,
            self.msg_type & 0xFF,
            self.seq & 0xFFFFFFFF,
            self.payload_len & 0xFFFFFFFF,
        )

    @classmethod
    def unpack(cls, data: bytes) -> "MessageHeader":
        if len(data) != cls.SIZE:
            raise ValueError(f"Header phải đúng {cls.SIZE} bytes, nhận được {len(data)} bytes")
        magic, version, msg_type, seq, payload_len = struct.unpack(cls.FORMAT, data)
        if magic != MAGIC_WORD:
            raise ValueError(f"Sai chữ ký đồng bộ magic: 0x{magic:04X} (kỳ vọng 0x{MAGIC_WORD:04X})")
        if version != PROTO_VERSION:
            raise ValueError(f"Phiên bản giao thức không hỗ trợ: {version} (kỳ vọng {PROTO_VERSION})")
        if payload_len > MAX_PAYLOAD:
            raise ValueError(f"payload_len vượt MAX_PAYLOAD ({MAX_PAYLOAD}): {payload_len}")
        return cls(
            magic=magic,
            version=version,
            msg_type=msg_type,
            seq=seq,
            payload_len=payload_len,
        )


@dataclass
class AuthChallengePayload:
    """0x01: AUTH_CHALLENGE (16 bytes): nonce[16]."""
    nonce: bytes

    SIZE = 16

    def pack(self) -> bytes:
        if len(self.nonce) != self.SIZE:
            raise ValueError(f"AUTH_CHALLENGE nonce phải đúng {self.SIZE} bytes")
        return self.nonce

    @classmethod
    def unpack(cls, data: bytes) -> "AuthChallengePayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"AuthChallengePayload phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        return cls(nonce=bytes(data))


@dataclass
class AuthReqPayload:
    """
    0x02: AUTH_REQ (34 + id_len bytes):
        role:u8 | id_len:u8 (1..31) | id:ASCII[id_len] | digest[32]
    """
    role: int
    device_id: str
    digest: bytes

    def pack(self) -> bytes:
        if self.role not in (ClientRole.UAV, ClientRole.USER):
            raise ValueError(f"Role không hợp lệ: {self.role} (chỉ nhận 1=UAV, 2=USER)")
        id_bytes = self.device_id.encode("ascii")
        if not (1 <= len(id_bytes) <= 31) or b"\x00" in id_bytes:
            raise ValueError("device_id phải là chuỗi ASCII độ dài 1..31 ký tự, không chứa NUL")
        if len(self.digest) != 32:
            raise ValueError(f"digest phải đúng 32 bytes, nhận {len(self.digest)} bytes")
        return bytes([self.role & 0xFF, len(id_bytes)]) + id_bytes + self.digest

    @classmethod
    def unpack(cls, data: bytes) -> "AuthReqPayload":
        if len(data) < 35:
            raise ValueError(f"AuthReqPayload quá ngắn: {len(data)} bytes")
        role = data[0]
        id_len = data[1]
        if not (1 <= id_len <= 31) or len(data) != 34 + id_len:
            raise ValueError(f"AuthReqPayload độ dài không khớp: id_len={id_len}, total={len(data)}")
        id_bytes = data[2 : 2 + id_len]
        if b"\x00" in id_bytes:
            raise ValueError("device_id chứa byte NUL không hợp lệ")
        digest = data[2 + id_len :]
        return cls(role=role, device_id=id_bytes.decode("ascii"), digest=bytes(digest))


@dataclass
class AuthResPayload:
    """
    0x03: AUTH_RES (2 bytes khi lỗi, 18 bytes khi OK):
        status:u16 | [session_token[16] khi status == 0]
    """
    status: int
    session_token: bytes = b""

    @property
    def token_hex(self) -> str:
        return self.session_token.hex()

    def pack(self) -> bytes:
        hdr = struct.pack(">H", self.status & 0xFFFF)
        if self.status == ErrorCode.OK:
            if len(self.session_token) != 16:
                raise ValueError("Khi status == 0, session_token phải đúng 16 bytes")
            return hdr + self.session_token
        return hdr

    @classmethod
    def unpack(cls, data: bytes) -> "AuthResPayload":
        if len(data) < 2:
            raise ValueError(f"AuthResPayload quá ngắn: {len(data)} bytes")
        (status,) = struct.unpack_from(">H", data, 0)
        if status == ErrorCode.OK:
            if len(data) != 18:
                raise ValueError(f"AuthResPayload OK phải đúng 18 bytes, nhận {len(data)} bytes")
            return cls(status=status, session_token=bytes(data[2:18]))
        if len(data) not in (2, 18):
            raise ValueError(f"AuthResPayload lỗi có độ dài không hợp lệ: {len(data)} bytes")
        return cls(status=status, session_token=b"")


@dataclass
class CmdGotoPayload:
    """
    0x13: CMD_GOTO (12 bytes):
        lat_e7:i32 | lon_e7:i32 | alt_cm:i32
    """
    lat_e7: int
    lon_e7: int
    alt_cm: int

    FORMAT = ">3i"
    SIZE = struct.calcsize(FORMAT)  # 12 bytes

    def pack(self) -> bytes:
        if not (-900_000_000 <= self.lat_e7 <= 900_000_000):
            raise ValueError(f"lat_e7 ngoài miền [-90e7, 90e7]: {self.lat_e7}")
        if not (-1_800_000_000 <= self.lon_e7 <= 1_800_000_000):
            raise ValueError(f"lon_e7 ngoài miền [-180e7, 180e7]: {self.lon_e7}")
        if not (0 <= self.alt_cm <= 1_000_000):
            raise ValueError(f"alt_cm ngoài miền [0, 1000000]: {self.alt_cm}")
        return struct.pack(self.FORMAT, int(self.lat_e7), int(self.lon_e7), int(self.alt_cm))

    @classmethod
    def unpack(cls, data: bytes) -> "CmdGotoPayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"CmdGotoPayload phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        lat_e7, lon_e7, alt_cm = struct.unpack(cls.FORMAT, data)
        return cls(lat_e7=lat_e7, lon_e7=lon_e7, alt_cm=alt_cm)


@dataclass
class CmdSetModePayload:
    """0x16: CMD_SET_MODE (1 byte): mode:u8 (0=AUTO, 1=HOLD, 2=MANUAL)."""
    mode: int

    FORMAT = ">B"
    SIZE = 1

    def pack(self) -> bytes:
        if self.mode not in (SetModeValue.AUTO, SetModeValue.HOLD, SetModeValue.MANUAL):
            raise ValueError(f"mode không hợp lệ: {self.mode} (chỉ nhận 0, 1, 2)")
        return struct.pack(self.FORMAT, int(self.mode) & 0xFF)

    @classmethod
    def unpack(cls, data: bytes) -> "CmdSetModePayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"CmdSetModePayload phải đúng 1 byte, nhận {len(data)} bytes")
        (mode,) = struct.unpack(cls.FORMAT, data)
        return cls(mode=mode)


@dataclass
class CmdAckPayload:
    """
    0x17: CMD_ACK (7 bytes):
        status:u16 | cmd_type:u8 | cmd_seq:u32
    """
    status: int
    cmd_type: int
    cmd_seq: int

    FORMAT = ">HBI"
    SIZE = struct.calcsize(FORMAT)  # 7 bytes

    def pack(self) -> bytes:
        return struct.pack(
            self.FORMAT,
            self.status & 0xFFFF,
            self.cmd_type & 0xFF,
            self.cmd_seq & 0xFFFFFFFF,
        )

    @classmethod
    def unpack(cls, data: bytes) -> "CmdAckPayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"CmdAckPayload phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        status, cmd_type, cmd_seq = struct.unpack(cls.FORMAT, data)
        return cls(status=status, cmd_type=cmd_type, cmd_seq=cmd_seq)


@dataclass
class WaypointItem:
    """
    1 điểm hành trình (20 bytes):
        lat_e7:i32 | lon_e7:i32 | alt_cm:i32 | hold_ms:u16 | action:u16 | radius_cm:u32
    action: 0=waypoint, 1=takeoff, 2=land, 3=RTL, 4=hover, 5=loiter.
    """
    lat_e7: int
    lon_e7: int
    alt_cm: int
    hold_ms: int = 0
    action: int = 0
    radius_cm: int = 100

    FORMAT = ">3i2HI"
    SIZE = struct.calcsize(FORMAT)  # 20 bytes

    def pack(self) -> bytes:
        if not (-900_000_000 <= self.lat_e7 <= 900_000_000):
            raise ValueError(f"lat_e7 ngoài miền hợp lệ: {self.lat_e7}")
        if not (-1_800_000_000 <= self.lon_e7 <= 1_800_000_000):
            raise ValueError(f"lon_e7 ngoài miền hợp lệ: {self.lon_e7}")
        if not (0 <= self.alt_cm <= 1_000_000):
            raise ValueError(f"alt_cm ngoài miền hợp lệ: {self.alt_cm}")
        if not (0 <= self.action <= 5):
            raise ValueError(f"action ngoài miền 0..5: {self.action}")
        if self.radius_cm <= 0:
            raise ValueError(f"radius_cm phải > 0: {self.radius_cm}")
        return struct.pack(
            self.FORMAT,
            int(self.lat_e7),
            int(self.lon_e7),
            int(self.alt_cm),
            self.hold_ms & 0xFFFF,
            self.action & 0xFFFF,
            self.radius_cm & 0xFFFFFFFF,
        )

    @classmethod
    def unpack(cls, data: bytes) -> "WaypointItem":
        if len(data) != cls.SIZE:
            raise ValueError(f"WaypointItem phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        lat_e7, lon_e7, alt_cm, hold_ms, action, radius_cm = struct.unpack(cls.FORMAT, data)
        return cls(
            lat_e7=lat_e7,
            lon_e7=lon_e7,
            alt_cm=alt_cm,
            hold_ms=hold_ms,
            action=action,
            radius_cm=radius_cm,
        )


@dataclass
class CmdWaypointPayload:
    """
    0x15: CMD_WAYPOINT (độ dài biến thiên 2 + 20 * count bytes, count 1..50):
        count:u16 | waypoint[count]
    """
    waypoints: List[WaypointItem] = field(default_factory=list)

    COUNT_FORMAT = ">H"

    def pack(self) -> bytes:
        count = len(self.waypoints)
        if not (1 <= count <= MAX_WAYPOINTS):
            raise ValueError(f"waypoint_count phải trong [1, {MAX_WAYPOINTS}], hiện có {count}")
        buf = bytearray(struct.pack(self.COUNT_FORMAT, count))
        for wp in self.waypoints:
            buf.extend(wp.pack())
        return bytes(buf)

    @classmethod
    def unpack(cls, data: bytes) -> "CmdWaypointPayload":
        if len(data) < 2:
            raise ValueError(f"CmdWaypointPayload quá ngắn: {len(data)} bytes")
        (count,) = struct.unpack_from(cls.COUNT_FORMAT, data, 0)
        if not (1 <= count <= MAX_WAYPOINTS):
            raise ValueError(f"waypoint_count không hợp lệ: {count}")
        expected_len = 2 + count * WaypointItem.SIZE
        if len(data) != expected_len:
            raise ValueError(f"CmdWaypointPayload phải đúng {expected_len} bytes, nhận {len(data)} bytes")
        items = [
            WaypointItem.unpack(data[2 + i * WaypointItem.SIZE : 2 + (i + 1) * WaypointItem.SIZE])
            for i in range(count)
        ]
        return cls(waypoints=items)


@dataclass
class TelemetryPayload:
    """
    0x20 (sau 16B token trên UDP) & 0x21 (TCP TELEMETRY_PUSH) — Cố định 52 bytes:
        offset  0: u64 timestamp_ms
        offset  8: i32 lat_e7
        offset 12: i32 lon_e7
        offset 16: i32 alt_cm
        offset 20: i16 roll_cdeg
        offset 22: i16 pitch_cdeg
        offset 24: u16 yaw_cdeg
        offset 26: u16 heading_cdeg
        offset 28: u16 ground_speed_cm_s
        offset 30: u16 battery_mv
        offset 32: u8  flight_mode (0..6)
        offset 33: u8  flags (bit0=armed, bit1=gps_fix, bit2=rtl_active, bit3=low_battery)
        offset 34: u8  satellites
        offset 35: i8  rssi (dBm)
        offset 36: i16 temp_cdeg (0.01 °C)
        offset 38: u16 humidity_cpct (0.01 %)
        offset 40: u16 pressure_x10hpa (0.1 hPa)
        offset 42: u16 pm25_ugm3 (µg/m³)
        offset 44: u16 wind_cm_s (cm/s)
        offset 46: i16 x_cm (vị trí local X ước tính, cm; hợp lệ khi flags bit4)
        offset 48: i16 y_cm (vị trí local Y ước tính, cm)
        offset 50: byte[2] reserved (gửi 0)
    """
    timestamp_ms: int = 0
    lat_e7: int = 0
    lon_e7: int = 0
    alt_cm: int = 0
    roll_cdeg: int = 0
    pitch_cdeg: int = 0
    yaw_cdeg: int = 0
    heading_cdeg: int = 0
    ground_speed_cm_s: int = 0
    battery_mv: int = 12600
    flight_mode: int = int(FlightMode.DISARMED)
    flags: int = int(TelemetryFlags.GPS_FIX)
    satellites: int = 12
    rssi: int = -55
    temp_cdeg: int = 2650
    humidity_cpct: int = 6200
    pressure_x10hpa: int = 10132
    pm25_ugm3: int = 18
    wind_cm_s: int = 120
    reserved: bytes = b"\x00\x00\x00\x00\x00\x00"

    FORMAT = ">Q3i2h4H3Bbh4H6s"
    SIZE = struct.calcsize(FORMAT)  # 52 bytes

    @property
    def lat_deg(self) -> float:
        return self.lat_e7 / 1e7

    @property
    def lon_deg(self) -> float:
        return self.lon_e7 / 1e7

    @property
    def alt_m(self) -> float:
        return self.alt_cm / 100.0

    @property
    def roll_deg(self) -> float:
        return self.roll_cdeg / 100.0

    @property
    def pitch_deg(self) -> float:
        return self.pitch_cdeg / 100.0

    @property
    def yaw_deg(self) -> float:
        return self.yaw_cdeg / 100.0

    @property
    def heading_deg(self) -> float:
        return self.heading_cdeg / 100.0

    @property
    def speed_m_s(self) -> float:
        return self.ground_speed_cm_s / 100.0

    @property
    def temp_c(self) -> float:
        return self.temp_cdeg / 100.0

    @property
    def humidity_pct(self) -> float:
        return self.humidity_cpct / 100.0

    @property
    def pressure_hpa(self) -> float:
        return self.pressure_x10hpa / 10.0

    @property
    def is_armed(self) -> bool:
        return bool(self.flags & TelemetryFlags.ARMED)

    @property
    def has_gps_fix(self) -> bool:
        return bool(self.flags & TelemetryFlags.GPS_FIX)

    @property
    def is_rtl_active(self) -> bool:
        return bool(self.flags & TelemetryFlags.RTL_ACTIVE)

    @property
    def is_low_battery(self) -> bool:
        return bool(self.flags & TelemetryFlags.LOW_BATTERY)

    @property
    def x_cm(self) -> int:
        return struct.unpack_from(">h", self.reserved, 0)[0]

    @property
    def y_cm(self) -> int:
        return struct.unpack_from(">h", self.reserved, 2)[0]

    @property
    def has_local_position(self) -> bool:
        return bool(self.flags & TelemetryFlags.LOCAL_POS)

    @property
    def battery_percent(self) -> int:
        """Quy đổi battery_mv sang % ước lượng (khớp server/web_gateway.py cho pin 3S 10.5V..12.6V, có hỗ trợ 1S)."""
        if self.battery_mv <= 0:
            return 0
        if self.battery_mv < 5000:
            # Pin 1S LiPo (3300 mV .. 4200 mV)
            return int(round(max(0.0, min(100.0, (self.battery_mv - 3300) / 9.0))))
        # Pin 3S LiPo (10500 mV .. 12600 mV) như trong server/web_gateway.py
        return int(round(max(0.0, min(100.0, (self.battery_mv - 10500) / 21.0))))

    def pack(self) -> bytes:
        res6 = (self.reserved or b"")[:6].ljust(6, b"\x00")
        return struct.pack(
            self.FORMAT,
            self.timestamp_ms & 0xFFFFFFFFFFFFFFFF,
            int(self.lat_e7),
            int(self.lon_e7),
            int(self.alt_cm),
            max(-32768, min(32767, int(self.roll_cdeg))),
            max(-32768, min(32767, int(self.pitch_cdeg))),
            int(self.yaw_cdeg) & 0xFFFF,
            int(self.heading_cdeg) & 0xFFFF,
            int(self.ground_speed_cm_s) & 0xFFFF,
            int(self.battery_mv) & 0xFFFF,
            int(self.flight_mode) & 0xFF,
            int(self.flags) & 0xFF,
            int(self.satellites) & 0xFF,
            max(-128, min(127, int(self.rssi))),
            max(-32768, min(32767, int(self.temp_cdeg))),
            int(self.humidity_cpct) & 0xFFFF,
            int(self.pressure_x10hpa) & 0xFFFF,
            int(self.pm25_ugm3) & 0xFFFF,
            int(self.wind_cm_s) & 0xFFFF,
            res6,
        )

    @classmethod
    def unpack(cls, data: bytes) -> "TelemetryPayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"TelemetryPayload phải đúng {cls.SIZE} bytes, nhận được {len(data)} bytes")
        (
            timestamp_ms,
            lat_e7,
            lon_e7,
            alt_cm,
            roll_cdeg,
            pitch_cdeg,
            yaw_cdeg,
            heading_cdeg,
            ground_speed_cm_s,
            battery_mv,
            flight_mode,
            flags,
            satellites,
            rssi,
            temp_cdeg,
            humidity_cpct,
            pressure_x10hpa,
            pm25_ugm3,
            wind_cm_s,
            reserved,
        ) = struct.unpack(cls.FORMAT, data)
        return cls(
            timestamp_ms=timestamp_ms,
            lat_e7=lat_e7,
            lon_e7=lon_e7,
            alt_cm=alt_cm,
            roll_cdeg=roll_cdeg,
            pitch_cdeg=pitch_cdeg,
            yaw_cdeg=yaw_cdeg,
            heading_cdeg=heading_cdeg,
            ground_speed_cm_s=ground_speed_cm_s,
            battery_mv=battery_mv,
            flight_mode=flight_mode,
            flags=flags,
            satellites=satellites,
            rssi=rssi,
            temp_cdeg=temp_cdeg,
            humidity_cpct=humidity_cpct,
            pressure_x10hpa=pressure_x10hpa,
            pm25_ugm3=pm25_ugm3,
            wind_cm_s=wind_cm_s,
            reserved=reserved,
        )


@dataclass
class UavTelemetryDatagram:
    """0x20: TELEMETRY (UDP UAV -> Server, 68 bytes): token[16] | telemetry[52]."""
    session_token: bytes
    telemetry: TelemetryPayload

    SIZE = 16 + TelemetryPayload.SIZE  # 68 bytes

    def pack(self) -> bytes:
        if len(self.session_token) != 16:
            raise ValueError("session_token phải đúng 16 bytes")
        return self.session_token + self.telemetry.pack()

    @classmethod
    def unpack(cls, data: bytes) -> "UavTelemetryDatagram":
        if len(data) != cls.SIZE:
            raise ValueError(f"UavTelemetryDatagram phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        return cls(
            session_token=bytes(data[:16]),
            telemetry=TelemetryPayload.unpack(data[16:]),
        )


@dataclass
class SubscribePayload:
    """0x22: SUBSCRIBE (5 bytes): uav_id:u32 (=1) | rate_hz:u8 (0=all 20Hz, 1..20)."""
    uav_id: int = 1
    rate_hz: int = 0

    FORMAT = ">IB"
    SIZE = struct.calcsize(FORMAT)  # 5 bytes

    def pack(self) -> bytes:
        if self.rate_hz < 0 or self.rate_hz > 20:
            raise ValueError(f"rate_hz phải nằm trong 0..20, nhận {self.rate_hz}")
        return struct.pack(self.FORMAT, self.uav_id & 0xFFFFFFFF, self.rate_hz & 0xFF)

    @classmethod
    def unpack(cls, data: bytes) -> "SubscribePayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"SubscribePayload phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        uav_id, rate_hz = struct.unpack(cls.FORMAT, data)
        return cls(uav_id=uav_id, rate_hz=rate_hz)


@dataclass
class StatusResPayload:
    """0x41: STATUS_RES (55 bytes): status:u16 | telemetry[52] | mode:u8."""
    status: int
    telemetry: TelemetryPayload
    mode: int = 0

    SIZE = 2 + TelemetryPayload.SIZE + 1  # 55 bytes

    def pack(self) -> bytes:
        return struct.pack(">H", self.status & 0xFFFF) + self.telemetry.pack() + bytes([self.mode & 0xFF])

    @classmethod
    def unpack(cls, data: bytes) -> "StatusResPayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"StatusResPayload phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        (status,) = struct.unpack_from(">H", data, 0)
        telem = TelemetryPayload.unpack(data[2 : 2 + TelemetryPayload.SIZE])
        mode = data[54]
        return cls(status=status, telemetry=telem, mode=mode)


@dataclass
class GetHistoryPayload:
    """0x42: GET_HISTORY (20 bytes): from_ms:u64 | to_ms:u64 | max_samples:u32."""
    from_ms: int
    to_ms: int
    max_samples: int = 64

    FORMAT = ">2QI"
    SIZE = struct.calcsize(FORMAT)  # 20 bytes

    def pack(self) -> bytes:
        if self.from_ms > self.to_ms:
            raise ValueError("from_ms không được lớn hơn to_ms")
        if self.max_samples <= 0:
            raise ValueError("max_samples phải > 0")
        return struct.pack(
            self.FORMAT,
            self.from_ms & 0xFFFFFFFFFFFFFFFF,
            self.to_ms & 0xFFFFFFFFFFFFFFFF,
            self.max_samples & 0xFFFFFFFF,
        )

    @classmethod
    def unpack(cls, data: bytes) -> "GetHistoryPayload":
        if len(data) != cls.SIZE:
            raise ValueError(f"GetHistoryPayload phải đúng {cls.SIZE} bytes, nhận {len(data)} bytes")
        from_ms, to_ms, max_samples = struct.unpack(cls.FORMAT, data)
        return cls(from_ms=from_ms, to_ms=to_ms, max_samples=max_samples)


@dataclass
class HistoryResPayload:
    """0x43: HISTORY_RES (4 + count*52 bytes): status:u16 | count:u16 | telemetry[count]."""
    status: int
    samples: List[TelemetryPayload] = field(default_factory=list)

    def pack(self) -> bytes:
        buf = bytearray(struct.pack(">HH", self.status & 0xFFFF, len(self.samples) & 0xFFFF))
        for sample in self.samples:
            buf.extend(sample.pack())
        return bytes(buf)

    @classmethod
    def unpack(cls, data: bytes) -> "HistoryResPayload":
        if len(data) < 4:
            raise ValueError(f"HistoryResPayload quá ngắn: {len(data)} bytes")
        status, count = struct.unpack_from(">HH", data, 0)
        expected = 4 + count * TelemetryPayload.SIZE
        if len(data) != expected:
            raise ValueError(f"HistoryResPayload phải đúng {expected} bytes, nhận {len(data)} bytes")
        samples = [
            TelemetryPayload.unpack(
                data[4 + i * TelemetryPayload.SIZE : 4 + (i + 1) * TelemetryPayload.SIZE]
            )
            for i in range(count)
        ]
        return cls(status=status, samples=samples)


@dataclass
class EventPayload:
    """0x50: EVENT (11 + msg_len bytes): event_code:u16 | server_unix_ms:u64 | msg_len:u8 | ASCII[]."""
    event_code: int
    timestamp_ms: int
    message: str

    def pack(self) -> bytes:
        msg_bytes = self.message.encode("ascii", errors="replace")[:255]
        return (
            struct.pack(">HQB", self.event_code & 0xFFFF, self.timestamp_ms & 0xFFFFFFFFFFFFFFFF, len(msg_bytes))
            + msg_bytes
        )

    @classmethod
    def unpack(cls, data: bytes) -> "EventPayload":
        if len(data) < 11:
            raise ValueError(f"EventPayload quá ngắn: {len(data)} bytes")
        event_code, ts_ms, msg_len = struct.unpack_from(">HQB", data, 0)
        if len(data) != 11 + msg_len:
            raise ValueError(f"EventPayload độ dài không khớp: kỳ vọng {11 + msg_len}, nhận {len(data)}")
        msg = data[11:].decode("ascii", errors="replace")
        return cls(event_code=event_code, timestamp_ms=ts_ms, message=msg)


@dataclass
class ErrorPayload:
    """0x7F: ERROR (3 + msg_len bytes): status:u16 | msg_len:u8 | ASCII[]."""
    status: int
    message: str

    def pack(self) -> bytes:
        msg_bytes = self.message.encode("ascii", errors="replace")[:255]
        return struct.pack(">HB", self.status & 0xFFFF, len(msg_bytes)) + msg_bytes

    @classmethod
    def unpack(cls, data: bytes) -> "ErrorPayload":
        if len(data) < 3:
            raise ValueError(f"ErrorPayload quá ngắn: {len(data)} bytes")
        status, msg_len = struct.unpack_from(">HB", data, 0)
        if len(data) != 3 + msg_len:
            raise ValueError(f"ErrorPayload độ dài không khớp: kỳ vọng {3 + msg_len}, nhận {len(data)}")
        msg = data[3:].decode("ascii", errors="replace")
        return cls(status=status, message=msg)


def pack_message(msg_type: int, payload_bytes: bytes = b"", seq: int = 0) -> bytes:
    """Đóng gói hoàn chỉnh [MessageHeader (12B) + Payload] để gửi qua Socket."""
    header = MessageHeader(
        magic=MAGIC_WORD,
        version=PROTO_VERSION,
        msg_type=int(msg_type),
        seq=seq,
        payload_len=len(payload_bytes),
    )
    return header.pack() + payload_bytes


def recv_exact(sock: socket.socket, num_bytes: int) -> bytes:
    """
    Đọc chính xác `num_bytes` từ TCP socket bằng vòng lặp `while`
    (Chống dính/cắt gói TCP theo §4.3).
    Ném ConnectionError nếu đối tác đóng kết nối (recv() == 0).
    """
    buf = bytearray()
    while len(buf) < num_bytes:
        chunk = sock.recv(num_bytes - len(buf))
        if not chunk:
            raise ConnectionError("Kết nối TCP đã bị đóng từ phía đối tác (recv() == 0)")
        buf.extend(chunk)
    return bytes(buf)


def recv_tcp_message(sock: socket.socket) -> Tuple[MessageHeader, bytes]:
    """
    Đọc 1 khung thông điệp hoàn chỉnh từ luồng TCP:
    1. Đọc đúng 12 bytes Header và kiểm tra magic/version/payload_len.
    2. Dùng vòng lặp while (`recv_exact`) đọc đủ `payload_len` bytes.
    """
    header_bytes = recv_exact(sock, HEADER_SIZE)
    header = MessageHeader.unpack(header_bytes)
    payload_bytes = b""
    if header.payload_len > 0:
        payload_bytes = recv_exact(sock, header.payload_len)
    return header, payload_bytes
