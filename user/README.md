# Ứng dụng Trạm Mặt Đất — Ground Control Station v1 (Thành viên 3)

Thư mục `user/` gồm **2 phiên bản độc lập 100%**, đều kết nối trực tiếp tới Central Server C v1 (`:8080`) bằng giao thức nhị phân v1:

1. **[`client_c/`](client_c/) — Phiên bản Thuần C99 + HTML (`127.0.0.1:8088`):**
   - Viết hoàn toàn bằng **C99 (0 external dependencies, không cần Python để chạy)** + 1 file giao diện [web/index.html](client_c/web/index.html) (`<canvas>` Radar 2D + SSE 20Hz).
   - Chạy nhanh: `cd user\client_c; .\start.bat` (tự build `build\uav_gcs_web.exe` và mở trình duyệt).
   - Build & test C: `cd user\client_c; mingw32-make clean; mingw32-make test`.

2. **[`client_python/`](client_python/) — Phiên bản Thuần Python (`PyQt6`):**
   - Toàn bộ giao thức (`protocol.py`), luồng socket (`network_worker.py`), giao diện desktop (`main_window.py`) và giả lập server (`mock_server.py`) viết bằng Python.
   - Chạy nhanh: `cd user\client_python; .\start.bat` (hoặc `python main.py`).
   - Test: `cd user\client_python; python test_week1_2.py`.
