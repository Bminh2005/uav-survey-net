# Ứng dụng Trạm Mặt Đất - Ground Control Station v1 (Thành viên 3)

Thư mục này chứa mã nguồn Ứng dụng Điều khiển & Giám sát UAV (**GCS Client GUI**) viết bằng **Python + PyQt6**, tương thích trực tiếp 100% với **Server C v1** (`server/docs/PROTOCOL.md`, `server/src/tcp_server.c`).

## 1. Cấu trúc Mã nguồn

- `protocol.py`: Giao thức nhị phân v1 chuẩn **Big-Endian (`>`)**, không dùng `float`:
  - **Header 12 bytes (`>HBBII`)**: `magic=0xBEEF`, `version=1`, `msg_type`, `seq`, `payload_len` (`<= 65535`).
  - **Xác thực Challenge-Response SHA-256**: `AUTH_CHALLENGE (0x01)` $\rightarrow$ `AUTH_REQ (0x02)` với `digest = SHA256(nonce || SHA256(salt || password))` $\rightarrow$ `AUTH_RES (0x03)`.
  - **Lệnh điều khiển & ACK**: `CMD_TAKEOFF (0x10)`, `CMD_LAND (0x11)`, `CMD_RTL (0x12)`, `CMD_GOTO (0x13)`, `CMD_ARM (0x14)`, `CMD_WAYPOINT (0x15)`, `CMD_SET_MODE (0x16)`, `CMD_ACK (0x17)`.
  - **Viễn trắc 52 bytes & Truy vấn**: `TELEMETRY_PUSH (0x21)`, `SUBSCRIBE (0x22)`, `UNSUBSCRIBE (0x23)`, `PING/PONG (0x30/0x31)`, `GET_STATUS/STATUS_RES (0x40/0x41)`, `GET_HISTORY/HISTORY_RES (0x42/0x43)`, `EVENT (0x50)`, `ERROR (0x7F)`.
- `network_worker.py`: Luồng phụ `TcpClientWorker` (`QThread`) xử lý toàn bộ kết nối TCP `:8080` (xác thực, tự động `SUBSCRIBE` nhận `TELEMETRY_PUSH` 20Hz, gửi lệnh kèm `seq`, đối chiếu `CMD_ACK`, trả lời `PONG` copy `seq`, gom chunk `HISTORY_RES`, bắt sự kiện `EVENT`/`ERROR`).
- `map_widget.py`: Màn hình Radar 2D hiển thị vị trí ước tính (cm) theo tọa độ số nguyên cố định `lat_e7` / `lon_e7`, hỗ trợ click trực tiếp để gửi `CMD_GOTO (0x13)`.
- `main_window.py`: Giao diện chính gồm 3 khu vực:
  1. **Kết nối Server v1**: IP, TCP Port (`8080`), User (`operator`), Pass (`user-demo`, có nút Hiện/Ẩn), Salt hex (`00112233445566778899aabbccddeeff`).
  2. **Bảng Viễn trắc**: Chế độ bay (`0..6`), cờ trạng thái (`ARMED`, `GPS FIX`, `Sats`, `RSSI`), động học (`Alt`, `Speed`, `Yaw/Heading`, `Roll`, `Pitch`, `X/Y`) và thanh Pin (`%` + `mV`).
  3. **Bảng Điều khiển Bay & Radar**: Nút `ARM/DISARM`, `CẤT CÁNH`, `HẠ CÁNH`, `VỀ TRẠM (RTL)`, chuyển chế độ `AUTO/HOLD/MANUAL`, nút `Trạng thái` / `Lịch sử`, cụm phím D-Pad theo bước `1~5 cm` (mặc định `1 cm`, gửi `CMD_GOTO`), Radar scale `15 cm` (`5 / 10 / 15 cm`) và Nhật ký giao thức.
- `mock_server.py`: Giả lập Central Server v1 & UAV Simulator 20Hz (hỗ trợ chạy cục bộ trên Windows không cần WSL/Linux).

---

## 2. Hướng dẫn Cài đặt & Chạy Ứng dụng

### Cài đặt thư viện
```powershell
cd user
pip install -r requirements.txt
```

### Cách 1: Chạy trực tiếp với Mock Server v1 trên Windows
Mở **2 cửa sổ PowerShell** tại thư mục `user/`:
- **Terminal 1:**
  ```powershell
  python mock_server.py
  ```
- **Terminal 2:**
  ```powershell
  python main.py
  ```
  Nhấn **Kết nối** (mặc định `operator` / `user-demo`), sau đó bấm **ARM** $\rightarrow$ **CẤT CÁNH** $\rightarrow$ điều khiển bằng D-Pad hoặc click trên Radar.

### Cách 2: Kết nối trực tiếp vào Server C v1 thật (`server/`)
1. Khởi chạy Server C trên Linux/WSL (`cd server && make run`).
2. Chạy `python main.py` trong `user/`, nhập IP của máy chạy Server C (mặc định `127.0.0.1` nếu chạy WSL trên cùng máy), giữ nguyên cổng `8080`, User `operator`, Pass `user-demo`, Salt `00112233445566778899aabbccddeeff`, rồi nhấn **Kết nối**.
