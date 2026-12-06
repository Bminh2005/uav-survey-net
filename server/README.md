# UAV Survey Net — Server C v1

Server Linux C theo thiết kế mới: **epoll + một storage thread**, một UAV và nhiều User.
TCP nhận xác thực/lệnh/heartbeat; UDP nhận telemetry từ UAV; TCP đẩy telemetry tới User.
Server không còn tự giả lập drone bên trong.

```text
Drone --TCP/UDP--> Server C --TCP nội bộ--> Web gateway --HTTP/WebSocket--> Web
       <--lệnh---          <--lệnh/ACK---              <--lệnh từ web----
```

Web gateway là thành phần **phía server**, không sửa mã client hay firmware ESP32.
Server C tiếp tục xử lý giao thức UAV v1. Gateway chuyển đổi HTTP/WebSocket sang
kết nối ROLE_USER của server C, không mô phỏng hoặc tự thực thi lệnh bay.

## Kết nối web hiện có

Tại `server/`, cài môi trường cho phần HTTP/WebSocket một lần:

```bash
python3 -m venv .venv
.venv/bin/pip install -r requirements-web.txt
```

Nếu Ubuntu thiếu module venv: `sudo apt install python3-venv`.

Chạy server C ở terminal thứ nhất:

```bash
make run
```

Chạy cổng web ở terminal thứ hai, vẫn tại `server/`:

```bash
make web PYTHON=.venv/bin/python
```

Mở [http://localhost:8090](http://localhost:8090), đăng nhập bằng tài khoản User
trong `config/accounts.txt`: demo là `operator` / `user-demo`.
Trình duyệt hiển thị hộp đăng nhập HTTP Basic; gateway tạo session cookie HttpOnly.
Trang `web/web_client.html` được phục vụ nguyên bản, hai endpoint hiện có
`GET /api/telemetry` và `POST /api/waypoint` đã được nối vào server C.
Khi UAV chưa kết nối/chưa gửi telemetry, API trả 503; không tạo dữ liệu giả.

Web cũ chưa có nút ARM. Có thể gửi lệnh ARM qua API phía server trước khi cất cánh:

```bash
curl -u operator:user-demo http://localhost:8090/api/command \
  -H 'Content-Type: application/json' -d '{"command":"arm"}'
```

Đây là lệnh toggle ARM/DISARM, không gọi lặp tùy ý. Server không tự ARM khi web
gửi TAKEOFF. Phản hồi lệnh chỉ báo thành công sau ACK thật từ UAV.
Nếu thử bằng simulator thay cho thiết bị thật, chạy `python3 tools/uav_sim.py`
ở một terminal khác. Phía drone thực tế phải dùng đúng đặc tả UAV v1.

Gateway cũng có `/ws` để client dùng WebSocket JSON, và API status/history.
Chi tiết nằm ở [WEB_API.md](docs/WEB_API.md).
`--host 0.0.0.0` cho gateway lắng nghe trên các interface khi cần demo qua LAN.

## Chạy trong Ubuntu / WSL

Từ thư mục gốc dự án:

```bash
cd server
make
./bin/uav_server config/server.conf
```

Cần GCC, Make, Python 3 để chạy các công cụ demo. Không cần thư viện Python bên ngoài.
Riêng web gateway cần `aiohttp` theo `requirements-web.txt`.
Có thể build bằng CMake nếu máy đã cài: `cmake -S . -B build && cmake --build build`.

Mở terminal Ubuntu thứ hai, cũng đứng ở `server/`:

```bash
python3 tools/uav_sim.py
```

Terminal thứ ba:

```bash
python3 tools/user_cli.py watch
```

Terminal thứ tư để điều khiển:

```bash
python3 tools/user_cli.py arm
python3 tools/user_cli.py takeoff
python3 tools/user_cli.py goto 1000 1000 1500
python3 tools/user_cli.py status
python3 tools/user_cli.py history
python3 tools/user_cli.py rtl
```

GOTO dùng lat/lon nhân 10^7, alt theo cm. `arm` toggle ARM/DISARM;
không cho disarm khi đang bay. Sau RTL hạ cánh, ARM tường minh mở khóa.
`Ctrl+C` để dừng server; server đóng socket, drain storage queue và join thread.

Tài khoản demo: UAV `uav01` / `uav-demo`; User `operator` / `user-demo`.
Salt demo được đặt mặc định trong công cụ. Tạo tài khoản riêng:

```bash
python3 tools/create_account.py ten_user 2
```

Thêm dòng được in vào `config/accounts.txt`, truyền salt của tài khoản bằng
`--salt HEX` ở client. `--id`, `--password` (User) hoặc `--secret` (UAV) đổi thông tin đăng nhập.
Server chỉ lưu hash, không lưu password gốc. Restart server sau khi đổi tài khoản.

## Kiểm thử

```bash
make test
```

Kiểm tra thêm HTTP/WebSocket với server C thực tế:

```bash
make test-web PYTHON=.venv/bin/python
```

Kiểm tra hash/serialization; xác thực và phân quyền; 20 User + UAV; header sai;
khung chia nhỏ/dính; 50 waypoint; ACK đúng User khi trùng seq; telemetry UDP token,
đúng kích thước và thứ tự; fan-out; history; CSV; timeout; fd lifecycle; reload;
back-pressure; simulator tự RTL ba pha khi mất heartbeat.

Để kiểm tra tài nguyên bằng Valgrind nếu đã cài:

```bash
SERVER_PREFIX='valgrind --leak-check=full --show-leak-kinds=all --track-fds=yes --error-exitcode=99' python3 tests/test_server.py
```

Bằng chứng vận hành khi demo:

```bash
ss -tnp | grep ':8080'
tail -f telemetry_log.csv
sudo tcpdump -i lo -w /tmp/uav-demo.pcap 'port 8080 or port 8081'
```

Thử watchdog: restart simulator bằng `python3 tools/uav_sim.py --drop-after 5`,
ARM rồi TAKEOFF ngay. Sau khi kênh điều khiển im lặng 3s, simulator log
CLIMB → RETURN → LAND → LANDED. Server báo OFFLINE khi mất PONG 6s.
Sau offline, UDP session cũ bị từ chối; simulator vẫn tự RTL cục bộ.

## Mã nguồn

- `src/main.c`: signal handler chỉ đặt cờ; khởi chạy server.
- `src/tcp_server.c`: epoll, vòng đời client, framing, xác thực, chuyển lệnh/ACK,
  nhận UDP, fan-out, ring/history, heartbeat và yêu cầu RTL theo ngưỡng.
- `src/protocol.c`: tuần tự hóa theo offset, SHA-256, số ngẫu nhiên từ hệ điều hành.
- `src/config.c`: đọc/kiểm tra config và tài khoản.
- `src/storage.c`: queue có mutex/condition variable và CSV worker.
- `web_gateway.py`: thành phần server nhận HTTP/WebSocket, xác thực User, chuyển lệnh,
  chờ ACK và trả telemetry từ server C; không sửa trang web.
- `tools/`: client v1 và simulator riêng, viết Python để dễ thử trong WSL.
- `tests/`: kiểm thử server C thực tế, không dùng server Python thay thế.
- `docs/PROTOCOL.md`: wire format và các chỗ thiết kế PDF cần thống nhất.
- `config/uav-server.service`: mẫu systemd, cần tạo user/thư mục phù hợp khi triển khai.
- `practice/`: bài tập bạn tự viết, được Git bỏ qua.

## Lưu ý tương thích

**Header mới 12 byte và opcode mới không tương thích GUI/ESP32/server Python cũ.**
Các phần đó chưa được chuyển đổi trong lần viết lại server này. Dùng công cụ trong
`tools/` để chạy toàn bộ luồng mới. `include/protocol_defs.h` giữ cho code legacy;
server mới dùng `include/protocol.h`.
Riêng web HTML hiện có đã được kết nối qua các endpoint tương thích của gateway;
không cần thay đổi JavaScript để dùng hai endpoint cũ.

PDF có mâu thuẫn về hash xác thực, kích thước telemetry và vị trí token UDP.
Cách thống nhất được ghi đầy đủ trong [đặc tả giao thức](docs/PROTOCOL.md).
SIGHUP reload timer/ngưỡng; thay port, accounts hoặc log path cần restart.
GET_HISTORY trả tối đa 4096 mẫu trong RAM; CSV là lưu trữ dài hạn.
Simulator dùng mô hình chuyển động đơn giản: hover/loiter được minh họa bằng giữ vị trí,
không mô phỏng động lực học hoặc vòng bay loiter thực tế.
