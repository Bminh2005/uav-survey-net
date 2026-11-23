# 🖥️ UAV Survey Net - Central Server (Thành viên 2)

Mã nguồn Máy chủ Trung tâm (**Central Server**) phục vụ Đề tài 11 - Hệ thống Điều khiển & Giám sát Thiết bị bay Khảo sát Môi trường:
- Được viết bằng **C chuẩn POSIX Linux** (có `Makefile` & `CMakeLists.txt`).
- Kèm theo phiên bản **Python** (`server_py.py`) để chạy và kiểm thử trực tiếp trên Windows/macOS.
- Code được thiết kế **tinh giản, rõ ràng, đúng và đủ** theo đặc tả giao thức nhị phân `giaothuc.pdf`.

---

## 🎯 Chức Năng Cốt Lõi Của Server

1. **Kênh TCP Nhận Lệnh Điều Khiển (Port 8080)**:
   - Tiếp nhận kết nối và xác thực thiết bị: `AUTH_REQ` (`0x01` - 48 bytes) -> phản hồi `AUTH_RES` (`0x02` - 33 bytes, token).
   - Tiếp nhận danh sách tọa độ hành trình: `CMD_WAYPOINT` (`0x04` - 802 bytes) -> phản hồi `PONG` (`0x0B`).
   - Tiếp nhận lệnh can thiệp tức thời: `CMD_ACTION` (`0x05`: 1 = Takeoff, 2 = Land, 3 = RTL).
   - Cơ chế đọc `recv_exact()` chống cắt dính gói tin trên luồng TCP stream.
2. **Kênh UDP Telemetry Tốc Độ Cao 20Hz (Port 8081)**:
   - **Tích hợp bộ giả lập thiết bị bay đơn giản**: Cập nhật vị trí (Lat, Lon, Alt) tịnh tiến theo mục tiêu Waypoint hoặc lệnh Action.
   - **Bắn luồng gói tin nhị phân `TELEMETRY` (`0x03` - 34 bytes) chu kỳ 50ms (20Hz) về Client (GCS)**.

---

## 📁 Cấu Trúc Mã Nguồn Thư Mục `server/`

```text
server/
├── include/
│   ├── protocol_defs.h      # Khai báo cấu trúc Header 8B (Magic 0xBEEF), Waypoint, Telemetry 34B
│   └── tcp_server.h         # Khai báo cấu trúc Server, trạng thái UAV, hàm chuyển đổi Big-Endian
├── src/
│   ├── tcp_server.c         # Logic Server C: Tiếp nhận TCP, nạp Waypoints, luồng phát UDP Telemetry 20Hz
│   └── main.c               # Entrypoint chương trình C
├── scripts/
│   ├── server_py.py         # Bản Server Python tinh giản chạy trực tiếp trên Windows (TCP 8080 & UDP 8081)
│   ├── test_client_tcp.py   # Client kiểm thử gửi lệnh xác thực & nạp tọa độ qua TCP
│   └── run_demo.py          # Kịch bản kiểm thử tích hợp tự động (TCP + UDP Telemetry 20Hz)
├── Makefile                 # Biên dịch mã nguồn C trên Linux (`make`)
├── CMakeLists.txt           # Biên dịch mã nguồn C bằng `cmake`
└── README.md
```

---

## 🚀 Hướng Dẫn Chạy & Kiểm Thử

### Cách 1: Chạy Server Python trên Windows

Từ thư mục gốc dự án:
```powershell
python server/scripts/server_py.py
```
Server sẽ lắng nghe kênh TCP tại cổng `8080` và phát UDP Telemetry tại cổng `8081`.

### Cách 2: Kiểm thử gửi tọa độ TCP
Mở thêm một cửa sổ terminal khác và chạy:
```powershell
python server/scripts/test_client_tcp.py
```

### Cách 3: Kiểm thử tích hợp tự động toàn diện
Chạy kịch bản tự động kiểm tra cả luồng TCP và UDP:
```powershell
python server/scripts/run_demo.py
```

### Cách 4: Kết nối với GCS Client GUI (Thành viên 3)
1. Chạy server (`server_py.py` trên Windows hoặc `./bin/uav_server` trên Linux).
2. Chạy ứng dụng giao diện của Thành viên 3:
   ```powershell
   cd user
   python main.py
   ```
3. Nhấn **"Kết nối"** (IP `127.0.0.1`, TCP `8080`, UDP `8081`) -> GCS sẽ tự động nhận dữ liệu Telemetry 20Hz và hiển thị trạng thái bay.

---

### Cách 5: Biên dịch & Chạy Server C trên Linux (Ubuntu/Debian)
```bash
cd server
make
./bin/uav_server 8080 8081
```
