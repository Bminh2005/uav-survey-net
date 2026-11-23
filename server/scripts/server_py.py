#!/usr/bin/env python3
"""
UAV Survey Net - Central Server (Python)
Phiên bản tinh giản, chạy trực tiếp trên Windows/macOS/Linux.

Chức năng:
1. TCP Server (Cổng 8080):
   - Nhận xác thực AUTH_REQ (0x01) -> Phản hồi AUTH_RES (0x02)
   - Nhận danh sách tọa độ CMD_WAYPOINT (0x04) -> Phản hồi PONG (0x0B)
   - Nhận lệnh can thiệp CMD_ACTION (0x05: 1=Takeoff, 2=Land, 3=RTL)
   - Nhận nhịp tim PING (0x0A) -> Phản hồi PONG (0x0B)
2. UDP Telemetry (Cổng 8081 - 20Hz):
   - Bắn dữ liệu Telemetry (0x03) chu kỳ 50ms về Client
"""

import math
import socket
import struct
import sys
import threading
import time

TCP_PORT = 8080
UDP_PORT = 8081
MAGIC = 0xBEEF

# Mã lệnh (OpCode)
OP_AUTH_REQ = 0x01
OP_AUTH_RES = 0x02
OP_TELEMETRY = 0x03
OP_CMD_WAYPOINT = 0x04
OP_CMD_ACTION = 0x05
OP_PING = 0x0A
OP_PONG = 0x0B

def recv_exact(sock: socket.socket, n: int) -> bytes | None:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)

class SimpleUavServer:
    def __init__(self, tcp_port: int = TCP_PORT, udp_port: int = UDP_PORT):
        self.tcp_port = tcp_port
        self.udp_port = udp_port
        self.running = True

        # Trạng thái giả lập của UAV
        self.lock = threading.Lock()
        self.lat = 0.0
        self.lon = 0.0
        self.alt = 0.0
        self.speed = 0.0
        self.yaw = 0.0
        self.battery = 100
        self.flight_mode = 0  # 0: IDLE, 1: MISSION, 2: AUTO_RTL, 3: LANDED

        # Mục tiêu bay
        self.target_lat = 0.0
        self.target_lon = 0.0
        self.target_alt = 0.0
        self.has_target = False

        self.client_ip = "127.0.0.1"

    def udp_telemetry_loop(self):
        """Bắn gói tin Telemetry UDP 20Hz (50ms) tới Client."""
        udp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        dt = 0.05
        count = 0
        start_time = time.time()

        print(f"[UDP] Kích hoạt luồng phát Telemetry 20Hz tới cổng {self.udp_port}...")

        while self.running:
            time.sleep(dt)
            with self.lock:
                # 1. Cập nhật vị trí di chuyển theo mục tiêu
                if self.has_target:
                    d_lat = self.target_lat - self.lat
                    d_lon = self.target_lon - self.lon
                    dist = math.hypot(d_lat, d_lon)

                    if dist < 0.00002:
                        self.lat = self.target_lat
                        self.lon = self.target_lon
                        self.speed = 0.0
                        self.has_target = False
                        if self.flight_mode == 2:  # AUTO_RTL xong thì hạ cánh
                            self.target_alt = 0.0
                    else:
                        step = min(dist, 0.000015)
                        self.lat += (d_lat / dist) * step
                        self.lon += (d_lon / dist) * step
                        self.speed = 1.5
                        yaw = math.degrees(math.atan2(d_lon, d_lat))
                        self.yaw = (yaw + 360.0) % 360.0

                # 2. Cập nhật độ cao
                if self.alt < self.target_alt:
                    self.alt = min(self.target_alt, self.alt + 0.1)
                elif self.alt > self.target_alt:
                    self.alt = max(self.target_alt, self.alt - 0.1)

                if self.target_alt == 0.0 and self.alt == 0.0 and not self.has_target:
                    if self.flight_mode != 0:
                        self.flight_mode = 3  # LANDED

                # 3. Giảm nhẹ pin khi bay
                if self.alt > 0.5 and self.battery > 5:
                    if count % 40 == 0:
                        self.battery -= 1

                # Đóng gói Payload Telemetry (34 bytes: >I7f2B)
                elapsed_ms = int((time.time() - start_time) * 1000) & 0xFFFFFFFF
                telem_payload = struct.pack(
                    ">I7f2B",
                    elapsed_ms,
                    float(self.lat),
                    float(self.lon),
                    float(self.alt),
                    0.0, 0.0,
                    float(self.yaw),
                    float(self.speed),
                    int(self.battery),
                    int(self.flight_mode)
                )

            # Header cố định 8 bytes: >HBBI
            header = struct.pack(">HBBI", MAGIC, OP_TELEMETRY, 0, len(telem_payload))
            packet = header + telem_payload

            # Gửi tới Client và loopback
            try:
                udp_sock.sendto(packet, (self.client_ip, self.udp_port))
                if self.client_ip != "127.0.0.1":
                    udp_sock.sendto(packet, ("127.0.0.1", self.udp_port))
            except Exception:
                pass

            count += 1
            if count % 40 == 1:  # In log mỗi 2 giây
                print(f"[UDP 20Hz] Pos:({self.lat:+.6f}, {self.lon:+.6f}) | Cao:{self.alt:4.1f}m | Spd:{self.speed:3.1f}m/s | Pin:{self.battery}% | Mode:{self.flight_mode}")

        udp_sock.close()

    def handle_client(self, sock: socket.socket, addr: tuple):
        print(f"\n[TCP] Client đã kết nối từ {addr[0]}:{addr[1]}")
        self.client_ip = addr[0]

        try:
            while self.running:
                hdr_bytes = recv_exact(sock, 8)
                if not hdr_bytes:
                    break

                magic, msg_type, status, plen = struct.unpack(">HBBI", hdr_bytes)
                if magic != MAGIC:
                    print(f"[TCP] Sai Magic: 0x{magic:04X}!")
                    break

                payload = recv_exact(sock, plen) if plen > 0 else b""

                # 1. Xác thực AUTH_REQ
                if msg_type == OP_AUTH_REQ:
                    dev_id = payload[:16].decode('utf-8', errors='ignore').rstrip('\x00')
                    print(f"[TCP] Xác thực thành công cho thiết bị: '{dev_id}'")
                    # Gửi AUTH_RES (33 bytes: status=0, token 32 bytes)
                    res_payload = struct.pack(">B32s", 0, b"TOK_UAV_OK".ljust(32, b'\x00'))
                    res_hdr = struct.pack(">HBBI", MAGIC, OP_AUTH_RES, 0, len(res_payload))
                    sock.sendall(res_hdr + res_payload)

                # 2. Nhận danh sách tọa độ CMD_WAYPOINT
                elif msg_type == OP_CMD_WAYPOINT:
                    count = struct.unpack(">H", payload[:2])[0]
                    print(f"[TCP] Nhận lệnh CMD_WAYPOINT gồm {count} điểm:")
                    offset = 2
                    for i in range(count):
                        lat, lon, alt, spd = struct.unpack(">4f", payload[offset:offset + 16])
                        offset += 16
                        print(f"  + Điểm {i+1}: Lat={lat:.6f}, Lon={lon:.6f}, Cao={alt:.1f}m, Tốc độ={spd:.1f}m/s")
                        if i == 0:
                            with self.lock:
                                self.target_lat = lat
                                self.target_lon = lon
                                self.target_alt = max(1.0, alt)
                                self.has_target = True
                                self.flight_mode = 1  # MISSION

                    # Phản hồi PONG xác nhận
                    sock.sendall(struct.pack(">HBBI", MAGIC, OP_PONG, 0, 0))

                # 3. Lệnh can thiệp tức thời CMD_ACTION
                elif msg_type == OP_CMD_ACTION:
                    action = payload[0]
                    with self.lock:
                        if action == 1:  # TAKEOFF
                            self.target_alt = 15.0
                            self.flight_mode = 1
                            print("[TCP] Lệnh TAKEOFF -> Cất cánh lên 15m!")
                        elif action == 2:  # LAND
                            self.target_alt = 0.0
                            self.has_target = False
                            print("[TCP] Lệnh LAND -> Đang hạ cánh!")
                        elif action == 3:  # RTL
                            self.target_lat = 0.0
                            self.target_lon = 0.0
                            self.target_alt = 15.0
                            self.has_target = True
                            self.flight_mode = 2
                            print("[TCP] Lệnh RTL -> Bay về trạm gốc (0, 0)!")

                # 4. Nhịp tim PING
                elif msg_type == OP_PING:
                    sock.sendall(struct.pack(">HBBI", MAGIC, OP_PONG, 0, 0))

        except Exception as e:
            print(f"[TCP] Kết thúc kết nối: {e}")
        finally:
            sock.close()
            print(f"[TCP] Đã đóng kết nối với {addr[0]}:{addr[1]}")

    def run(self):
        # Kích hoạt luồng UDP Telemetry
        threading.Thread(target=self.udp_telemetry_loop, daemon=True).start()

        # Mở TCP Server
        tcp_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        tcp_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        tcp_sock.bind(("0.0.0.0", self.tcp_port))
        tcp_sock.listen(5)

        print("=" * 60)
        print("  🚁 UAV SURVEY NET - SERVER PYTHON")
        print(f" * Cổng TCP Lệnh:      {self.tcp_port}")
        print(f" * Cổng UDP Telemetry: {self.udp_port} (20Hz)")
        print("=" * 60)

        try:
            while self.running:
                client_sock, addr = tcp_sock.accept()
                threading.Thread(target=self.handle_client, args=(client_sock, addr), daemon=True).start()
        except KeyboardInterrupt:
            print("\n[SERVER] Đang dừng máy chủ...")
        finally:
            self.running = False
            tcp_sock.close()

def main():
    tcp_port = int(sys.argv[1]) if len(sys.argv) > 1 else TCP_PORT
    udp_port = int(sys.argv[2]) if len(sys.argv) > 2 else UDP_PORT
    server = SimpleUavServer(tcp_port, udp_port)
    server.run()

if __name__ == "__main__":
    main()
