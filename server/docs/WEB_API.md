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
`battery_mv` là số đo gốc; battery % ước lượng theo pin 1S 3300..4200mV khi dưới
5000mV, ngược lại theo pin demo 3S 10500..12600mV.
Home radar là GPS armed đầu tiên gateway quan sát; trước đó tham chiếu (0,0).
`dx_cm`/`dy_cm` lấy từ `x_cm`/`y_cm` (vị trí local ước tính) khi telemetry bật
flags bit4; nếu không thì tính từ lat/lon GPS so với home. API trả thêm
`x_cm`, `y_cm`, `local_pos_valid` để phân biệt hai nguồn vị trí.
Mẫu còn có lat/lon, góc, RSSI, cảm biến môi trường, timestamp_ms, seq, age_ms.
Không có telemetry giả khi UAV chưa gửi dữ liệu.

Các API `/ws`, `/api/status`, `/api/history`, JSON mission/mode đã được bỏ để
thu gọn. Giao thức TCP vẫn giữ GET_STATUS, GET_HISTORY, mission và SET_MODE;
client TCP có thể sử dụng theo đặc tả trong `PROTOCOL.md`.

## Phạm vi bàn giao

Chỉ có mã server và thư viện chạy thật. Không kèm frontend, firmware, simulator,
CLI hay mã kiểm thử. `protocol.py` là helper giao thức mà gateway cần để chạy.
