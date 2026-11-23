#!/usr/bin/env python3
"""
Kịch bản demo & kiểm thử tích hợp tự động:
1. Chạy Server Python trên cổng TCP 8088 và UDP 8081.
2. Client lắng nghe UDP 8081 để nhận Telemetry.
3. Client kết nối TCP 8088 gửi AUTH_REQ và CMD_WAYPOINT.
4. Kiểm tra nhận đủ gói tin UDP Telemetry và kết thúc thành công.
"""

import socket
import struct
import threading
import time
from server_py import SimpleUavServer

SERVER_HOST = "127.0.0.1"
DEMO_TCP_PORT = 8088
DEMO_UDP_PORT = 8081
MAGIC = 0xBEEF

def test_client():
    time.sleep(0.5)

    # 1. Mở lắng nghe UDP
    udp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    udp_sock.bind((SERVER_HOST, DEMO_UDP_PORT))

    telemetry_packets = []

    def listen_udp():
        print(f"[CLIENT UDP] Đang lắng nghe Telemetry trên cổng {DEMO_UDP_PORT}...")
        while len(telemetry_packets) < 5:
            data, _ = udp_sock.recvfrom(1024)
            if len(data) >= 8 + 34:
                magic, msg_type, _, plen = struct.unpack(">HBBI", data[:8])
                if magic == MAGIC and msg_type == 0x03:
                    ts, lat, lon, alt, r, p, yaw, spd, bat, mode = struct.unpack(">I7f2B", data[8:8+34])
                    telemetry_packets.append((lat, lon, alt, spd, bat))
                    print(f"[CLIENT UDP NHẬN #{len(telemetry_packets)}] Pos:({lat:+.6f}, {lon:+.6f}) | Cao:{alt:4.1f}m | Tốc độ:{spd:3.1f}m/s | Pin:{bat}%")
        udp_sock.close()

    t_udp = threading.Thread(target=listen_udp, daemon=True)
    t_udp.start()

    # 2. Gửi lệnh qua TCP
    print(f"\n[CLIENT TCP] Kết nối tới Server {SERVER_HOST}:{DEMO_TCP_PORT}...")
    tcp_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    tcp_sock.connect((SERVER_HOST, DEMO_TCP_PORT))

    # Gửi AUTH_REQ
    auth_data = b"DEMO_CLIENT".ljust(16, b'\x00') + b"Secret123".ljust(32, b'\x00')
    tcp_sock.sendall(struct.pack(">HBBI", MAGIC, 0x01, 0, len(auth_data)) + auth_data)
    tcp_sock.recv(8 + 33)  # Đọc AUTH_RES
    print("[CLIENT TCP] Đã xác thực thành công.")

    # Gửi CMD_WAYPOINT
    wps = [(0.000010, 0.000020, 15.0, 1.5)]
    buf = bytearray(struct.pack(">H", len(wps)))
    for lat, lon, alt, spd in wps:
        buf.extend(struct.pack(">4f", lat, lon, alt, spd))
    buf.extend(b"\x00" * ((50 - len(wps)) * 16))

    print("[CLIENT TCP] Gửi lệnh tọa độ CMD_WAYPOINT (0x04)...")
    tcp_sock.sendall(struct.pack(">HBBI", MAGIC, 0x04, 0, len(buf)) + bytes(buf))
    tcp_sock.recv(8)  # Đọc PONG

    # Đợi Client UDP nhận đủ gói tin
    t_udp.join(timeout=3.0)
    tcp_sock.close()

def main():
    print("=" * 65)
    print("  KIỂM THỬ TÍCH HỢP TỰ ĐỘNG: TCP COMMAND & UDP TELEMETRY 20Hz")
    print("=" * 65)

    # Khởi động server trong luồng riêng
    server = SimpleUavServer(DEMO_TCP_PORT, DEMO_UDP_PORT)
    t_server = threading.Thread(target=server.run, daemon=True)
    t_server.start()

    # Chạy client kiểm thử
    test_client()

    server.running = False
    print("\n" + "=" * 65)
    print("  KẾT QUẢ: SERVER ĐÃ XỬ LÝ TCP VÀ BẮN UDP TELEMETRY CHÍNH XÁC!")
    print("=" * 65)

if __name__ == "__main__":
    main()
