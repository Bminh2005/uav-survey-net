#!/usr/bin/env python3
"""
Script kiểm thử kết nối TCP tới Server:
1. Gửi gói tin AUTH_REQ (0x01) -> nhận AUTH_RES (0x02)
2. Gửi gói tin CMD_WAYPOINT (0x04) nạp danh sách 3 điểm tọa độ
"""

import socket
import struct
import sys
import time

SERVER_IP = "127.0.0.1"
SERVER_PORT = 8080
MAGIC = 0xBEEF

OP_AUTH_REQ = 0x01
OP_AUTH_RES = 0x02
OP_CMD_WAYPOINT = 0x04

HEADER_FORMAT = ">HBBI"
WAYPOINT_FORMAT = ">4f"
MAX_WAYPOINTS = 50

def main():
    ip = sys.argv[1] if len(sys.argv) > 1 else SERVER_IP
    port = int(sys.argv[2]) if len(sys.argv) > 2 else SERVER_PORT

    print(f"[*] Đang kết nối TCP tới {ip}:{port}...")
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        sock.connect((ip, port))
        print("  -> Kết nối thành công!")
    except Exception as e:
        print(f"  [LỖI] Không thể kết nối: {e}")
        return

    # 1. Gửi AUTH_REQ
    print("[*] Gửi AUTH_REQ (0x01)...")
    dev_id = b"GCS_USER_01".ljust(16, b'\x00')
    secret = b"MySecret2026".ljust(32, b'\x00')
    auth_payload = dev_id + secret
    sock.sendall(struct.pack(HEADER_FORMAT, MAGIC, OP_AUTH_REQ, 0, len(auth_payload)) + auth_payload)

    # Đọc AUTH_RES
    res_hdr = sock.recv(8)
    if len(res_hdr) == 8:
        _, msg_type, status, plen = struct.unpack(HEADER_FORMAT, res_hdr)
        res_data = sock.recv(plen)
        if msg_type == OP_AUTH_RES and status == 0:
            token = res_data[1:33].decode('utf-8', errors='ignore').rstrip('\x00')
            print(f"  -> Xác thực thành công! Token: '{token}'")
        else:
            print(f"  [!] Thất bại: msg_type=0x{msg_type:02X}, status={status}")

    time.sleep(0.5)

    # 2. Gửi CMD_WAYPOINT (0x04)
    sample_points = [
        (0.000010, 0.000015, 15.0, 1.2),
        (0.000020, -0.000010, 20.0, 1.5),
        (0.000000, 0.000000, 10.0, 0.8),
    ]

    print(f"\n[*] Gửi CMD_WAYPOINT (0x04) gồm {len(sample_points)} điểm...")
    buf = bytearray(struct.pack(">H", len(sample_points)))
    for lat, lon, alt, spd in sample_points:
        buf.extend(struct.pack(WAYPOINT_FORMAT, lat, lon, alt, spd))
    # Đệm đủ 50 phần tử để gói tin đúng 802 bytes
    buf.extend(b"\x00" * ((MAX_WAYPOINTS - len(sample_points)) * 16))

    sock.sendall(struct.pack(HEADER_FORMAT, MAGIC, OP_CMD_WAYPOINT, 0, len(buf)) + bytes(buf))

    # Nhận phản hồi PONG xác nhận
    resp_hdr = sock.recv(8)
    if len(resp_hdr) == 8:
        _, msg_type, _, _ = struct.unpack(HEADER_FORMAT, resp_hdr)
        print(f"  -> Server đã nhận tọa độ và phản hồi OpCode: 0x{msg_type:02X}")

    sock.close()
    print("[*] Đã đóng kết nối.")

if __name__ == "__main__":
    main()
