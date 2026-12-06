# Giao tiếp web ở phía server

`web_gateway.py` chạy cùng phía với server C, dùng aiohttp cho HTTP/WebSocket.
Server C vẫn là nơi xác thực kết nối User/UAV, định tuyến lệnh và lưu telemetry.
Không thay đổi firmware ESP32 hay file HTML/JavaScript của web client.

```text
UAV <-- TCP 8080 / UDP 8081 --> Server C <-- TCP User --> Gateway :8090 <-- Web
```

## Đăng nhập và phiên

- Lần đầu mở `/`, trình duyệt nhận HTTP 401 + WWW-Authenticate và hỏi User/password.
  Chỉ chấp nhận tài khoản role=2 từ file accounts cấu hình cho server C.
- Gateway kiểm tra hash mật khẩu rồi mở kết nối TCP ROLE_USER và thực hiện
  challenge-response đúng chuẩn v1. Không đưa hash/token UAV vào mã web.
- Mỗi session cookie có kết nối TCP và bảng request/ACK riêng. Các browser khác
  nhau không dùng chung pending request. Tối đa 64 session, 32 request đang chờ mỗi session.
- Cookie HttpOnly, SameSite=Strict. Phiên không hoạt động 15 phút được thu hồi;
  session có WebSocket đang mở vẫn được giữ. Backend mất kết nối làm session vô hiệu;
  lần truy cập tiếp cần thông tin đăng nhập để mở lại kết nối.
- Gateway trả lời PING/PONG với core tự động, không bắt web thực hiện heartbeat TCP.
- POST và WebSocket có Origin khác origin của gateway sẽ bị từ chối.
- Mặc định HTTP chỉ bind localhost. HTTP Basic không mã hóa mật khẩu trên đường truyền;
  khi triển khai ngoài môi trường demo cần kết thúc HTTPS/WSS ở reverse proxy.
  Credentials không được ghi vào log gateway.

## Endpoint tương thích web hiện tại

### GET /api/telemetry

Trả mẫu gần nhất đã nhận từ C core, không tạo mẫu giả. Các trường chính:

```json
{"online":true,"lat":0.00001,"lon":0.00002,"alt":15.0,"speed":1.5,
 "battery":71,"battery_mv":12000,"mode":1,"flight_mode":1,
 "dx_cm":0,"dy_cm":0,"timestamp_ms":1234,"seq":1,"age_ms":20}
```

Đơn vị: lat/lon độ; alt m; speed m/s; pin gốc mV; battery % chỉ là ước lượng
theo khoảng 10500..12600mV của pin demo 3S. `mode` ánh xạ về enum của web cũ
(0 idle, 1 mission, 2 RTL, 3 landed); `flight_mode` giữ enum v1.
dx/dy là khoảng cách cm tính từ GPS armed đầu tiên của phiên quan sát;
nếu chưa có home thì tham chiếu (0,0). Không tự tạo lại home vật lý trên UAV.
Các trường môi trường: temperature °C, humidity %, pressure_hpa, pm25 µg/m³,
wind m/s. Không có mẫu/mẫu cũ/UAV offline/core offline: HTTP 503.

### POST /api/waypoint

Payload mà web cũ đang gửi:

```json
{"lat":0.00003,"lon":0.00004,"alt":20,"speed":1.2}
```

Gateway đóng gói CMD_WAYPOINT v1 một điểm, hold=0, action=0, radius=100cm.
Giao thức mới không có trường speed cho waypoint: speed được kiểm tra và ghi
trong `warnings` của response là không được chuyển; không giả vờ đã đặt tốc độ.

Hoặc payload action: `{"action":1}` TAKEOFF, 2 LAND, 3 RTL, 4 ARM toggle.
Web cũ chỉ có nút 1..3. Dùng API ARM tường minh nếu client chưa có nút này.
Gateway không tự ARM và không tự đổi trạng thái drone.

Trả HTTP 200 khi đã có CMD_ACK(OK) từ UAV:

```json
{"ok":true,"seq":4,"command_type":21,"status":0}
```

## API bổ sung

| Endpoint | Nội dung |
|---|---|
| POST /api/command | `{"command":"arm"}`, `takeoff`, `land`, `rtl` |
| POST /api/command | `{"command":"goto","lat":0,"lon":0,"alt":15}` |
| POST /api/command | `{"command":"mode","mode":0}`: 0 AUTO, 1 HOLD, 2 MANUAL |
| POST /api/command | `{"command":"mission","waypoints":[{"lat":0,"lon":0,"alt":15,"hold_ms":0,"action":0,"radius_cm":100}]}` |
| GET /api/status | Gửi GET_STATUS tới core, trả mẫu nếu còn mới |
| GET /api/history?from_ms=0&to_ms=9999999999999&max_samples=128 | Lấy ring history của core, tối đa 4096 mẫu |

HTTP lỗi có dạng `{"ok":false,"error":"...","code":11}`:
400 JSON/giá trị sai; 401 chưa đăng nhập; 403 sai Origin; 409 UAV từ chối lệnh;
429 quá nhiều pending; 503 UAV/core offline; 504 hết thời gian chờ ACK.
Gateway không tự retry lệnh điều khiển sau timeout hoặc reconnect.

## WebSocket /ws

Đăng nhập cùng origin trước rồi kết nối `ws://localhost:8090/ws`.
WebSocket này dùng JSON, không yêu cầu trình duyệt hiểu header TCP 12 byte.
Ví dụ client gửi:

```json
{"id":"req-1","command":"takeoff"}
```

Server trả sau ACK UAV:

```json
{"type":"ack","id":"req-1","ok":true,"seq":5,"command_type":16,"status":0}
```

Message server chủ động đẩy:

- `{"type":"connected","user":"operator"}`
- `{"type":"telemetry","data":{...}}`
- `{"type":"event","code":1,"message":"UAV_OFFLINE"}`
- `{"type":"error","id":"req-1","error":"...","code":12}`
- `{"type":"connection","online":false}` khi core mất kết nối.

Hàng đợi mỗi WebSocket 8 message; bỏ mẫu telemetry mới khi queue đầy.
Không chặn core TCP vì web đọc chậm. WebSocket quá chậm bị đóng rõ ràng;
không báo ACK thành công thay cho lệnh chưa được UAV chấp nhận.

## Chạy và kiểm thử

Từ `server/`:

```bash
make run
# Terminal khác:
make web PYTHON=.venv/bin/python
# Kiểm thử tự khởi chạy core ở port riêng, không cần phần cứng:
make test-web PYTHON=.venv/bin/python
```

Test dùng một peer UAV trong mã kiểm thử để xác nhận chuyển byte/ACK, không
thay đổi code ESP32. File web được so hash trước/sau và HTTP trả đúng nội dung gốc.
