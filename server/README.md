# UAV Survey Net — Server

Server là trung gian: nhận lệnh từ web, chuyển tới UAV, chờ ACK và chuyển
telemetry từ UAV về web. Server không tự mô phỏng hoặc điều khiển chuyến bay.

```text
Drone <-- TCP 8080 / UDP 8081 --> Server C <-- TCP --> HTTP gateway :8090 <-- Web
```

## Chạy trong Ubuntu / WSL

Cài thư viện một lần:

```bash
sudo apt install build-essential libssl-dev python3-venv
cd server
python3 -m venv .venv
.venv/bin/pip install -r requirements-web.txt
```

Terminal 1, tại `server/`:

```bash
make run
```

Terminal 2, cũng tại `server/`:

```bash
make web PYTHON=.venv/bin/python
```

Gateway chỉ mở API tại `http://localhost:8090/api/...`, không chứa giao diện web.
Tài khoản User demo `operator` / `user-demo`, gửi bằng HTTP Basic Authorization.
Người làm frontend tự xây dựng/chạy web; phần ESP32 cũng thuộc thành viên khác.
Phía drone cần thực hiện đúng [giao thức v1](docs/PROTOCOL.md).
Chưa có UAV hoặc chưa có telemetry thì API trả lỗi 503, không tạo dữ liệu giả.

Nếu frontend chạy tại origin khác, ví dụ cổng 5173, chạy gateway bằng:

```bash
.venv/bin/python web_gateway.py --web-origin http://localhost:5173
```

Gateway cho phép CORS đúng origin cấu hình, gồm preflight và header Authorization.

Web cũ chưa có nút ARM; gửi một lần trước khi cất cánh:

```bash
curl -u operator:user-demo http://localhost:8090/api/command \
  -H 'Content-Type: application/json' -d '{"command":"arm"}'
```

ARM là toggle: gọi lại sẽ yêu cầu DISARM. Server không tự ARM khi nhận TAKEOFF.
Chỉ trả thành công sau khi UAV ACK. `Ctrl+C` dừng từng tiến trình.

## Đọc code theo thứ tự

1. `src/main.c`: đăng ký tín hiệu rồi gọi `server_run()`.
2. `src/config.c`: đọc cổng, timeout, tài khoản và đường dẫn CSV.
3. `src/tcp_server.c`: `server_run()` tạo socket và vòng `epoll`;
   `accept_clients()` nhận client; `read_client()` tách khung;
   `handle_message()` xác thực/chuyển lệnh; `receive_udp()` chuyển telemetry.
4. `src/protocol.c`: đọc/ghi số big-endian. SHA-256 và random gọi OpenSSL,
   không tự viết thuật toán mật mã.
5. `src/storage.c`: một thread ghi CSV qua queue, không chặn vòng mạng.
6. `web_gateway.py`: xác thực HTTP Basic và chuyển HTTP API sang TCP v1; không phục vụ HTML.

Mỗi User web dùng một kết nối TCP; các tab cùng tài khoản dùng chung kết nối,
nhưng mỗi request có seq riêng để không nhận nhầm ACK. Không có hệ cookie/session
riêng. Vẫn giữ epoll, giới hạn buffer, heartbeat, token UDP, lưu CSV và lịch sử TCP.

Để giảm phần phải học, bản này bỏ WebSocket và API JSON status/history/mission/mode
chưa được trang web sử dụng. Web hiện có vẫn dùng `GET /api/telemetry` và
`POST /api/waypoint`; API `/api/command` bổ sung ARM và các lệnh bay cơ bản.
Các lệnh/lịch sử đầy đủ theo PDF vẫn có trên giao thức TCP.
RTL, watchdog bay, pin thấp và geofence do UAV thực hiện; server chỉ chuyển lệnh
RTL từ User và báo các cờ UAV gửi về. Xem [WEB_API.md](docs/WEB_API.md).

## Tài khoản và thư viện chạy thật

Tài khoản được lưu trong `config/accounts.txt` theo dạng:

```text
ID ROLE SALT_HEX HASH_HEX
```

Role 1 là UAV, role 2 là User. Salt là 16 byte; hash là
`SHA256(salt || password)` gồm 32 byte, ghi dạng hex.
Tài khoản demo: User `operator` / `user-demo`, UAV `uav01` / `uav-demo`.

`protocol.py` chỉ giữ các hằng giao thức và hàm đóng header cần cho gateway.
Toàn bộ mã tools, simulator, CLI và kiểm thử đã được bỏ theo phạm vi bàn giao;
không còn target `make test` hoặc `make test-web`.

`config/server.conf` cấu hình cổng/timeout/log và failsafe (`user_loss_ms`,
`pong_loss_ms`); SIGHUP reload timeout/failsafe, các thay đổi cổng/tài khoản/đường
dẫn log cần restart. CSV flush mỗi mẫu, xoay file ở 64 MiB.
History TCP chỉ lấy 4096 mẫu gần nhất trong RAM. Header v1 12 byte không tương thích
GUI Python/ESP32 cũ; hai phần client đó không bị sửa trong phạm vi server.
Mã server Python/giao thức cũ, CMake và mẫu systemd đã được bỏ; dùng `Makefile`.
`practice/`, binary, cache và `.venv/` được Git bỏ qua.
