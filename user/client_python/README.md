# GCS Client v1 — Phiên bản Thuần Python (`client_python/`)

Phiên bản giao thức nhị phân v1 & TCP Worker viết hoàn toàn bằng Python (`PyQt6`), chạy độc lập không phụ thuộc thư mục ngoài.

## Cấu trúc file
- `main.py` / `start.bat`: Điểm khởi chạy ứng dụng GUI (`MainWindow`).
- `main_window.py`: Giao diện điều khiển, Telemetry Dashboard & Radar.
- `map_widget.py`: Màn hình Radar 2D fixed-point `lat_e7` / `lon_e7`.
- `protocol.py`: Giao thức nhị phân v1 (Header 12B, SHA-256 Challenge-Response, Telemetry 52B).
- `network_worker.py`: Luồng nền `TcpClientWorker` (`QThread` + `select` 50ms).
- `mock_server.py`: Giả lập Central Server v1 & UAV Simulator 20Hz để kiểm thử cục bộ.
- `test_week1_2.py`: Bộ kiểm thử tự động 7 test cases.

## Cách chạy nhanh
```powershell
pip install -r requirements.txt
# Terminal 1 (nếu test không cần Server C WSL):
python mock_server.py
# Terminal 2 (hoặc double-click start.bat):
python main.py
```

## Chạy kiểm thử tự động
```powershell
python test_week1_2.py
```
