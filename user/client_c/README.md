# GCS Client v1 — Phiên bản 100% C99 + HTML (`client_c/`)

Ứng dụng Ground Control Station viết **hoàn toàn bằng C99 thuần (0 thư viện ngoài, không cần Python runtime hay PyQt6)**, giao tiếp TCP nhị phân v1 trực tiếp tới Central Server (`:8080`) và nhúng sẵn HTTP + SSE server nội bộ (`127.0.0.1:8088`) để hiển thị giao diện HTML5 + Radar 2D `<canvas>` ([web/index.html](web/index.html)).

## Cấu trúc mã nguồn
- `include/` & `src/`:
  - `platform.{h,c}`: Trừu tượng Winsock2/Win32 (Windows) và POSIX/`pthread` (Linux/WSL).
  - `sha256.{h,c}`: SHA-256 chuẩn FIPS 180-4 (tùy chọn `USE_OPENSSL=1`).
  - `uav_protocol.{h,c}`: Toàn bộ giao thức nhị phân v1 (Framing 12B, Auth SHA-256, Fixed-Point 52B, Waypoint 20B/điểm, Labels UTF-8).
  - `uav_client.{h,c}`: Luồng nền TCP client (Send Queue FIFO, `select` 50ms, Watchdog 3s, gom chunk `HISTORY_RES`, `PING/PONG`).
  - `web_main.c`: HTTP + Server-Sent Events (SSE) nội bộ phục vụ `web/index.html` và đẩy telemetry/ACK/event 20Hz lên trình duyệt.
- `web/index.html`: Giao diện điều khiển GCS Dark Theme + Radar 2D `<canvas>` offline hoàn toàn.
- `tests/test_c_core.c`: Bộ unit test thuần C.
- `tests/test_web_e2e.py`: Script kiểm thử tích hợp HTTP/SSE ↔ `MockCentralServer` (chỉ dùng khi chạy test).

## Biên dịch & Chạy nhanh
### Trên Windows (MinGW-W64)
```powershell
# Double-click start.bat (tự build build\uav_gcs_web.exe và mở trình duyệt)
.\start.bat

# Hoặc build & chạy unit test C thủ công:
mingw32-make clean
mingw32-make test
.\build\uav_gcs_web.exe --port 8088
```

### Trên Linux / WSL
```bash
make clean && make test
# Hoặc bật OpenSSL: make clean && make USE_OPENSSL=1 test
./build/uav_gcs_web --port 8088
```
Mở trình duyệt tại `http://127.0.0.1:8088`.
