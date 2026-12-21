# Giao thức server v1

Server Linux C triển khai mô hình **1 UAV + tối đa 127 User**, `epoll`
level-triggered và một storage thread. Không có thread riêng cho từng client.
UAV gửi telemetry UDP vào server; User nhận telemetry qua kết nối TCP đã xác thực.
Server không điều khiển phần cứng hoặc tự chạy mô phỏng bay.

## Các điểm cần thống nhất từ thiết kế PDF

1. PDF đồng thời yêu cầu lưu `SHA256(salt || secret)` và kiểm tra
   `SHA256(nonce || secret)`. Không thể tính biểu thức thứ hai từ hash đã lưu.
   Bản triển khai dùng `key = SHA256(salt || password)` và
   `digest = SHA256(nonce || key)`. Client được cấp salt cùng ID khi provision;
   salt không phải dữ liệu bí mật. File tài khoản chỉ lưu salt và key dạng hex.
   Đây là thay đổi công thức xác thực, các đầu UAV/User phải dùng cùng công thức.
2. Các trường telemetry trong PDF cộng lại thành **50 byte**, dù đặc tả ghi 52.
   Giữ kích thước 52 byte bằng cách dùng **reserved[6]** thay cho reserved[4].
   Bản mở rộng vị trí local dùng 4 byte đầu của reserved[6] cho `x_cm`/`y_cm`
   (i16 big-endian, xem bảng layout bên dưới) khi flags bit4 bật; 2 byte cuối vẫn 0.
3. PDF yêu cầu kiểm tra session token UDP nhưng chưa đặt token vào payload.
   Datagram UAV dùng `header | session_token[16] | telemetry[52]`:
   payload_len=68, toàn gói=80 byte. TCP TELEMETRY_PUSH chỉ mang telemetry[52].
4. ARM/DISARM cùng opcode 0x14 và payload rỗng: bản này quy ước **toggle**.
   Simulator từ chối disarm khi còn trên không. Sau RTL hạ cánh, ARM tường minh
   mở khóa. Chế độ telemetry: 0=DISARMED, 1=AUTO, 2=HOLD, 3=RTL,
   4=LAND, 5=MANUAL, 6=LANDED. SET_MODE vẫn dùng 0=AUTO, 1=HOLD, 2=MANUAL.
5. Thiết kế có chỗ ghi heartbeat server 3s, chỗ ghi 6s. Dùng **6s** theo §8.1;
   watchdog tự RTL phía UAV là **3s**. Tất cả timer server dùng CLOCK_MONOTONIC.

## Header 12 byte

| Offset | Kiểu | Nội dung |
|---|---|---|
| 0 | u16 | magic=0xBEEF |
| 2 | u8 | version=1 |
| 3 | u8 | msg_type |
| 4 | u32 | seq |
| 8 | u32 | payload_len, tối đa 65535 |

Mọi số nhiều byte là big-endian; số có dấu dùng bù hai. Không gửi struct C.
TCP là stream: giữ khung dở dang, xử lý tất cả khung hoàn chỉnh trong buffer.
Buffer vào đủ 12+65535 byte để chứa được payload cực đại hợp lệ.

## Opcode và payload

| Opcode | Tên | Payload |
|---|---|---|
| 01 | AUTH_CHALLENGE | nonce[16] ngẫu nhiên |
| 02 | AUTH_REQ | role:u8, id_len:u8, id:ASCII[1..31], digest[32] |
| 03 | AUTH_RES | status:u16; khi OK thêm token[16] |
| 10/11/12 | TAKEOFF/LAND/RTL | rỗng |
| 13 | GOTO | lat_e7:i32, lon_e7:i32, alt_cm:i32 |
| 14 | ARM/DISARM | rỗng, toggle |
| 15 | WAYPOINT | count:u16, waypoint[count] |
| 16 | SET_MODE | mode:u8 (0..2) |
| 17 | CMD_ACK | status:u16, cmd_type:u8, cmd_seq:u32 |
| 20 | TELEMETRY (UDP) | token[16], telemetry[52] |
| 21 | TELEMETRY_PUSH (TCP) | telemetry[52] |
| 22 | SUBSCRIBE | uav_id:u32=1, rate_hz:u8 (0=mọi mẫu; 1..20) |
| 23 | UNSUBSCRIBE | rỗng |
| 30/31 | PING/PONG | rỗng; PONG copy seq của PING |
| 40 | GET_STATUS | rỗng |
| 41 | STATUS_RES | status:u16, telemetry[52], mode:u8 |
| 42 | GET_HISTORY | from_ms:u64, to_ms:u64, max_samples:u32 |
| 43 | HISTORY_RES | status:u16, count:u16, telemetry[count] |
| 50 | EVENT | event_code:u16, server_unix_ms:u64, message_len:u8, ASCII[] |
| 7F | ERROR | status:u16, message_len:u8, ASCII[] |

Role: 1=UAV, 2=USER. Chỉ 1 UAV được xác thực tại một thời điểm.
Mỗi kết nối nhận challenge riêng; tối đa 3 lần sai, timeout mặc định 5s.
Client đã xác thực phải trả PONG đúng seq; gửi lệnh không thay thế PONG.

Waypoint 20 byte: `lat_e7:i32 | lon_e7:i32 | alt_cm:i32 | hold_ms:u16 |
action:u16 | radius_cm:u32`. Count 1..50; độ dài đúng `2 + 20*count`.
Action 0=waypoint, 1=takeoff, 2=land, 3=RTL, 4=hover, 5=loiter.
Server kiểm tra lat ±90°, lon ±180°, alt 0..10000m, radius>0, action 0..5.
GOTO dùng cùng miền tọa độ. UAV chịu trách nhiệm thực thi mission.

## Layout telemetry 52 byte

| Offset | Kiểu | Trường |
|---|---|---|
| 0 | u64 | timestamp_ms (sim dùng Unix milliseconds) |
| 8/12/16 | i32/i32/i32 | lat_e7 / lon_e7 / alt_cm |
| 20/22 | i16/i16 | roll_cdeg / pitch_cdeg |
| 24/26 | u16/u16 | yaw_cdeg / heading_cdeg |
| 28/30 | u16/u16 | ground_speed_cm_s / battery_mv |
| 32/33/34/35 | u8/u8/u8/i8 | flight_mode / flags / satellites / rssi |
| 36 | i16 | temp_cdeg |
| 38/40/42/44 | u16 | humidity_cpct / pressure_x10hpa / pm25_ugm3 / wind_cm_s |
| 46 | i16 | x_cm: vị trí local X ước tính (cm), dùng khi flags bit4 bật |
| 48 | i16 | y_cm: vị trí local Y ước tính (cm), dùng khi flags bit4 bật |
| 50 | byte[2] | reserved, gửi 0 |

Flags: bit0 armed, bit1 GPS fix, bit2 RTL active, bit3 low battery,
bit4 local position valid (`x_cm`/`y_cm` có ý nghĩa). Vùng reserved trước đây
gửi 0; nay 4 byte đầu mang vị trí local theo số nguyên 16-bit big-endian có dấu,
giữ nguyên kích thước telemetry 52 byte để tương thích ngược. UAV không có GPS
để bit1 bằng 0 và lat/lon bằng 0, chỉ bật bit4.
Server nhận UDP chỉ khi UAV TCP đang xác thực, IP trùng và token hợp lệ.
Gói sai, trùng hoặc cũ bị bỏ; seq uint32 xử lý cả wrap-around, đếm khoảng mất mẫu.
Đây là session binding, không phải mã hóa hay MAC chống sửa nội dung datagram.

## Chuyển lệnh, lịch sử và back-pressure

- Server cấp seq riêng khi forward tới UAV, lưu ánh xạ về client và seq gốc của User.
  Khi client ngắt, mọi pending của client đó mất owner trước khi slot được dùng lại. Hai User gửi cùng seq không nhận nhầm ACK.
  ACK từ UAV phải có header.seq=cmd_seq và đúng cmd_type. ACK trả User phục hồi seq gốc.
- Khi UAV offline, gửi ERROR(11). Khi chờ ACK quá command_ms, trả CMD_ACK(12).
  Server không tự gửi lại lệnh có thể gây tác dụng phụ.
- Lưu ring 4096 mẫu gần nhất; GET_HISTORY chỉ truy vấn ring, không đọc lại CSV.
  Trả từng chunk tối đa 64 mẫu, cùng seq; **chunk count=0 kết thúc**.
  max_samples bị giới hạn 4096, khoảng thời gian lấy cả hai đầu.
- SUBSCRIBE/UNSUBSCRIBE thành công không có ACK riêng; sai thì ERROR.
  Rate là giới hạn trên, không nội suy lại mẫu hoặc gửi bù.
- GET_STATUS trả mã offline khi UAV chưa sẵn sàng hoặc telemetry stale;
  các byte mẫu bằng 0 nếu chưa từng có mẫu. Telemetry stale sau timeout_ms phát EVENT(5).
- Queue ra mỗi client tối đa 1 MiB. Khi telemetry không còn chỗ, unsubscribe
  client chậm và log SLOW_CLIENT. Với phản hồi điều khiển bị tràn, đóng client đó.
- Queue storage 4096 mẫu: tràn bỏ mẫu cũ nhất, đếm dropped; event loop không
  chờ đĩa. Storage ghi CSV ngoài mutex, flush mỗi mẫu, rotation 64 MiB sang `.1`.
  Lỗi ghi được báo stderr và khiến exit status khác 0 lúc dừng.
- EVENT: 1=UAV_OFFLINE, 2=UAV_ONLINE, 3=LOW_BATTERY, 4=RTL,
  5=TELEMETRY_STALE. Chỉ gửi cho User đã xác thực.
- Server chỉ chuyển lệnh RTL do User gửi. UAV tự thực hiện watchdog, RTL ba pha,
  ngưỡng pin/geofence và gửi flags về server. LOW_BATTERY/RTL event dựa trên cờ
  UAV, không có thuật toán bay hoặc tự sinh lệnh bay trong server.
- Mất TCP UAV: server đánh dấu offline, không nhận thêm UDP của session đó;
  simulator tiếp tục RTL cục bộ. Log simulator là bằng chứng RTL sau khi offline.

Mã lỗi 0..13 theo PDF: OK, AUTH, NOT_AUTH, UNAUTHORIZED, BAD_MAGIC,
BAD_VERSION, PAYLOAD_TOO_BIG, BAD_FRAME, UNKNOWN_TYPE, WAYPOINT_COUNT,
INVALID_COORD, UAV_OFFLINE, BUSY, INTERNAL. Sai header TCP đóng kết nối;
sai payload/opcode trả ERROR và tiếp tục phục vụ client khác.

## Cấu hình và phạm vi tương thích

`config/server.conf` được đọc lúc khởi động. SIGHUP reload timer;
port, tài khoản, đường dẫn log yêu cầu restart và được log rõ nếu thay đổi lúc reload.
Đường dẫn trong config tương đối với working directory. Tài khoản demo chỉ để test.

GUI `user/` và ESP32 hiện dùng giao thức cũ 8 byte, **không tương thích** server v1.
Hai phần client đó nằm ngoài phạm vi chỉnh sửa server. Mã server giao thức cũ đã
được bỏ để tránh chạy nhầm; server hiện tại chỉ build bằng `Makefile`.
Mã công cụ và kiểm thử không nằm trong bản bàn giao. Gateway dùng `protocol.py` cho hằng giao thức và đóng khung.

Frontend riêng kết nối qua thành phần server `web_gateway.py`: HTTP API
được chuyển sang kết nối ROLE_USER v1; server không chứa HTML và không mở WebSocket.
Xem [WEB_API.md](WEB_API.md). Phần này không thay đổi giao thức UAV hay firmware.

SHA-256 và random dùng thư viện OpenSSL (`libssl-dev`, link `-lcrypto`).

## CMD_CALIB: hiệu chỉnh gyro ESP32 (0x18)

- USER gửi qua ROUTED_COMMAND, targets=1, inner opcode=0x18, payload rỗng.
  Server từ chối toàn bộ lệnh (ERR_BAD_FRAME) nếu targets khác 1.
- Server kiểm tra payload, quản lý pending/sequence như các lệnh khác. Nhánh mô phỏng trả ERR_UNKNOWN_TYPE, không chuyển opcode mới tới bridge PX4.
- ESP32 chỉ chấp nhận khi đã khởi tạo, có liên kết và DISARM; khi calib đang chạy, yêu cầu calib/ARM mới trả ERR_BUSY.
- Worker gọi hàm calib gyro có sẵn. TCP heartbeat/UDP telemetry không đợi worker. ACK CMD_ACK có cmd_type=0x18 và sequence tương ứng chỉ được gửi khi worker hoàn tất: OK hoặc ERR_INTERNAL.
- Giữ timeout chờ lệnh đủ cho hàm calib (mặc định command_ms=5000, hàm phần cứng chờ tối đa khoảng 2000 ms).
- Đường HTTP client C: POST /api/cmd/calib với JSON {"targets":1}; SIM hoặc targets khác 1 bị HTTP 400. Phiên bản network-only chưa hiện thực calib từ xa, trả lỗi không hỗ trợ.

Đích điều khiển hiện nhận targets=1 (ESP32 thật) hoặc targets=2 (mô phỏng); targets=3 bị từ chối ở HTTP, client C và server. Đăng ký nhận telemetry cả hai nguồn vẫn được giữ.

## Failsafe mất USER / mất PONG

- Không còn USER role=2 nào đang xác thực trong `user_loss_ms` (mặc định 5000 ms):
  server tự gửi `CMD_LAND` (0x11) qua TCP tới các UAV đang kết nối.
- UAV không trả PONG trong `pong_loss_ms` (mặc định 4500 ms; với `ping_ms=2000`
  tương đương khoảng 2 PING/PONG liên tiếp bị lỡ): server tự gửi `CMD_LAND` qua TCP
  tới UAV đó. Lệnh failsafe dùng đường TCP sẵn có, không gửi ACK cho USER.
- Phía ESP32 khi mất TCP/Wi-Fi hoặc PING thưa quá `LINK_WEAK_MS` (4,5 s) cũng tự
  hạ cánh tại chỗ rồi disarm thay vì cắt động cơ ngay. Hai tham số server nằm trong
  `config/server.conf` và được reload khi SIGHUP.

## Quyền điều khiển theo phiên USER

Mỗi drone lưu controller là chỉ số phiên USER trong server, độc lập với pending.owner (người nhận ACK của từng lệnh). Phiên đầu tiên xếp gửi thành công một lệnh hợp lệ nhận quyền; lệnh sai payload, UAV offline hoặc xếp gửi thất bại không nhận quyền. Các USER khác gửi lệnh tới cùng drone nhận ACK ERR_UNAUTHORIZED (3); SUBSCRIBE, GET_STATUS và GET_HISTORY không bị khóa và không chiếm quyền.

Quyền được nhả khi USER giữ quyền bị disconnect/timeout hoặc UAV của nhánh đó disconnect. Người giữ quyền được phân biệt theo phiên TCP, không theo tên tài khoản. ACK còn chờ của USER đã thoát được bỏ người nhận, không trả nhầm cho phiên thay thế dùng lại ô client. Failsafe owner=-1 được phép gửi LAND mà không chiếm quyền. Nếu người điều khiển mất kết nối và không có người tiếp nhận trong user_loss_ms, server gửi LAND cho drone đó dù vẫn còn USER chỉ xem.
