# HTTP API phía server

Bản gọn chỉ mở HTTP API tại localhost:8090, không có frontend và không mở WebSocket.
Không có route giao diện `/` hoặc `/web_client.html`. Frontend thuộc phần của thành viên khác.

## Xác thực

HTTP Basic với tài khoản role=2 trong `config/accounts.txt`. Trình duyệt tự hiện
hộp đăng nhập. Gateway kiểm tra hash và tạo một kết nối TCP v1 cho mỗi tài khoản.
Nhiều tab dùng chung kết nối, request vẫn có seq và ACK riêng. Không dùng cookie.
Tối đa 64 User web, 32 pending request/User, kết nối rảnh 15 phút được đóng.

Origin khác server chỉ được phép nếu cấu hình `--web-origin`, ví dụ
`--web-origin http://localhost:5173`. Gateway hỗ trợ OPTIONS preflight cho GET/POST,
header Authorization/Content-Type và gửi CORS header cả khi trả lỗi 401.
Client gửi HTTP Basic bằng Authorization; các origin khác không được cấu hình bị từ chối.
Mặc định bind localhost;
khi triển khai qua mạng ngoài môi trường demo, kết thúc HTTPS ở reverse proxy
vì HTTP Basic không mã hóa mật khẩu. Gateway không ghi mật khẩu vào log.

## Các endpoint

| Endpoint | Dữ liệu |
|---|---|
| GET /api/telemetry | Mẫu UAV gần nhất, lỗi 503 nếu offline hoặc quá cũ |
| POST /api/waypoint | `{"lat":0.00003,"lon":0.00004,"alt":20,"speed":1.2}` |
| POST /api/waypoint | `{"action":1}`: 1 TAKEOFF, 2 LAND, 3 RTL, 4 ARM toggle |
| POST /api/command | `{"command":"arm"}`, `takeoff`, `land`, `rtl` |
| POST /api/command | `{"command":"goto","lat":0,"lon":0,"alt":15}` |

Waypoint được chuyển thành CMD_WAYPOINT một điểm: hold=0, action=0, radius=100cm.
Lat/lon là độ, alt là mét; gateway đổi sang tọa độ e7 và cm.
Giao thức waypoint v1 không có speed: trường này được kiểm tra rồi báo không chuyển
trong `warnings` của response. Gateway không tự ARM hay tạo ACK thành công.

Lệnh thành công sau ACK UAV: `{"ok":true,"seq":4,"command_type":21,"status":0}`.
Lỗi: `{"ok":false,"error":"...","code":11}`.
HTTP 400: dữ liệu sai; 401: sai/chưa đăng nhập; 403: sai Origin;
409: UAV từ chối; 429: quá nhiều request; 503: offline; 504: hết hạn chờ ACK.
Không tự retry lệnh sau timeout, tránh thực thi hai lần.

## Telemetry

Các trường web đang dùng: `alt` m, `speed` m/s, `battery` %, `mode`, `dx_cm`, `dy_cm`.
Giữ `mode` cũ: 0 idle, 1 mission, 2 RTL, 3 landed; `flight_mode` là enum gốc v1.
`battery_mv` là số đo gốc; battery % ước lượng theo pin demo 3S 10500..12600mV.
Home radar là GPS armed đầu tiên gateway quan sát; trước đó tham chiếu (0,0).
Mẫu còn có lat/lon, góc, RSSI, cảm biến môi trường, timestamp_ms, seq, age_ms.
Không có telemetry giả khi UAV chưa gửi dữ liệu.

Các API `/ws`, `/api/status`, `/api/history`, JSON mission/mode đã được bỏ để
thu gọn. Giao thức TCP vẫn giữ GET_STATUS, GET_HISTORY, mission và SET_MODE;
các bài kiểm thử TCP trong `tests/` kiểm tra các chức năng đó.

## Kiểm thử

`make test-web PYTHON=.venv/bin/python` khởi chạy core C ở port riêng, kiểm tra
HTTP login, reuse kết nối, request đồng thời, chuyển lệnh/ACK, telemetry, lỗi/offline.
Test xác nhận không còn HTML/route giao diện, đồng thời kiểm tra CORS cho frontend riêng.
Không sửa code ESP32 hoặc code frontend bên ngoài server.
