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

Mở [http://localhost:8090](http://localhost:8090).
Trình duyệt hỏi tài khoản: demo `operator` / `user-demo`.
Web HTML/JavaScript và firmware ESP32 được giữ nguyên.
Phía drone cần thực hiện đúng [giao thức v1](docs/PROTOCOL.md).
Chưa có UAV hoặc chưa có telemetry thì API trả lỗi 503, không tạo dữ liệu giả.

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
6. `web_gateway.py`: xác thực HTTP Basic và chuyển hai API web sang TCP v1.

Mỗi User web dùng một kết nối TCP; các tab cùng tài khoản dùng chung kết nối,
nhưng mỗi request có seq riêng để không nhận nhầm ACK. Không có hệ cookie/session
riêng. Vẫn giữ epoll, giới hạn buffer, heartbeat, token UDP, lưu CSV và lịch sử TCP.

Để giảm phần phải học, bản này bỏ WebSocket và API JSON status/history/mission/mode
chưa được trang web sử dụng. Web hiện có vẫn dùng `GET /api/telemetry` và
`POST /api/waypoint`; API `/api/command` bổ sung ARM và các lệnh bay cơ bản.
Các lệnh/lịch sử đầy đủ theo PDF vẫn có trên giao thức TCP.
RTL, watchdog bay, pin thấp và geofence do UAV thực hiện; server chỉ chuyển lệnh
RTL từ User và báo các cờ UAV gửi về. Xem [WEB_API.md](docs/WEB_API.md).

## Kiểm thử

```bash
make test
make test-web PYTHON=.venv/bin/python
```

Test chạy server C thật với các peer kiểm thử: 20 User, xác thực, khung chia/dính,
50 waypoint, ACK đúng User, UDP token/thứ tự, history, CSV, timeout, client chậm,
đóng socket và HTTP. Không cần ESP32 để chạy test.

Kiểm tra bộ nhớ nếu đã cài Valgrind:

```bash
SERVER_PREFIX='valgrind --leak-check=full --track-fds=yes --error-exitcode=99' python3 tests/test_server.py
```

`tools/uav_sim.py` và `tools/user_cli.py` chỉ là công cụ thử, không phải code firmware
hay thành phần server. Có thể chạy simulator để thử web khi chưa có thiết bị.
Tài khoản UAV demo `uav01` / `uav-demo`. Tạo tài khoản mới bằng
`python3 tools/create_account.py ID ROLE`, rồi thêm kết quả vào `config/accounts.txt`.

`config/server.conf` cấu hình cổng/timeout/log; SIGHUP reload timeout, các thay đổi
cổng/tài khoản/đường dẫn log cần restart. CSV flush mỗi mẫu, xoay file ở 64 MiB.
History TCP chỉ lấy 4096 mẫu gần nhất trong RAM. Header v1 12 byte không tương thích
GUI Python/ESP32 cũ; hai phần client đó không bị sửa trong phạm vi server.
Mã server Python/giao thức cũ, CMake và mẫu systemd đã được bỏ; dùng `Makefile`.
`practice/`, binary, cache và `.venv/` được Git bỏ qua.
