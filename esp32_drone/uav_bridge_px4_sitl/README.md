# UAV Bridge PX4 SITL

Cầu nối **PX4 SITL** với **Server UAV Survey Net v1**. Bridge xuất hiện với server
như một UAV mô phỏng có `role=1` (mặc định `uav01-sim`):

```text
PX4 SIH/Gazebo  <-- MAVLink UDP :14540/:14580 -->  uav_bridge
                                                     |
                                          TCP 8080 — xác thực, lệnh, PING/PONG
                                          UDP 8081 — telemetry 20 Hz
                                                     v
                                                Server C
```

- Nhận lệnh `TAKEOFF / LAND / RTL / GOTO / ARM / SET_MODE / WAYPOINT` từ server và
  chuyển thành MAVLink cho PX4.
- Gửi MAVLink `GLOBAL_POSITION_INT`, `ATTITUDE`, `GPS_RAW_INT`, `SYS_STATUS`,
  `VFR_HUD`, `EXTENDED_SYS_STATE` thành telemetry 52 byte + token phiên UDP.
- Bridge **chủ động gửi heartbeat** tới PX4 trước. PX4 SITL dùng UDP onboard link
  và chỉ học địa chỉ partner sau khi nhận được gói đầu tiên, nếu không bridge sẽ
  chờ PX4 và PX4 chờ bridge (deadlock).

## 1. Yêu cầu

- Linux/WSL, `gcc`, `make`, `libssl-dev` (OpenSSL cho SHA-256).
- MAVLink C headers `c_library_v2` (thư mục có `common/mavlink.h`).
- Server C đã build (`server/`).
- PX4 SITL (SIH hoặc Gazebo) đang chạy.
- Tuỳ chọn: Hawkeye để hiển thị PX4 SIH.

Makefile tự tìm MAVLink headers theo thứ tự:

```text
~/mavlink/c_library_v2
~/.cache/uav-mavlink-v2
/opt/mavlink/c_library_v2
```

Nếu chưa có, tải một lần:

```bash
make mavlink-headers
```

Hoặc chỉ định thủ công:

```bash
make MAVLINK_INC=/duong/dan/c_library_v2
```

## 2. Build

```bash
cd esp32_drone/uav_bridge_px4_sitl
make
```

Binary nằm tại `build/uav_bridge`. Chạy thử nhanh:

```bash
make run
```

## 3. Chạy mô phỏng

Thứ tự đề nghị: **Server → PX4 SITL → Bridge → Web client**.

### 3.1. Server

```bash
cd server
make
./bin/uav_server config/server.conf
```

`config/server.conf` mặc định:

```text
tcp_port=8080
udp_port=8081
real_uav=uav01
sim_uav=uav01-sim
```

### 3.2. PX4 SITL

Ví dụ với SIH (nhẹ, không cần Gazebo):

```bash
cd /duong/dan/PX4-Autopilot
make px4_sitl_sih sihsim_quadx
```

Với Gazebo:

```bash
make px4_sitl gz_x500
```

Cấu hình MAVLink mặc định của PX4 SITL:

| Link | PX4 local | PX4 gửi tới / bridge bind | Dùng cho |
|---|---:|---:|---|
| Offboard | 14580 | 14540 | Bridge / MAVSDK / MAVROS |
| GCS | 18570 | 14550 | QGroundControl |

Bridge mặc định bind UDP **14540** và gửi heartbeat tới PX4 **14580**.
Nếu chạy PX4 instance N, bridge bind `14540+N` và gửi tới `14580+N`.

### 3.3. Bridge

Chạy nền hoặc terminal riêng:

```bash
cd esp32_drone/uav_bridge_px4_sitl
./build/uav_bridge
```

Mặc định:

| Tham số | Giá trị mặc định |
|---|---|
| Server TCP / UDP | `127.0.0.1:8080` / `127.0.0.1:8081` |
| Account | `uav01-sim` / `sim-demo` |
| Salt | `00112233445566778899aabbccddeeff` |
| PX4 | bind UDP `14540`, remote UDP `14580` |

Tham số dòng lệnh đầy đủ:

```text
./build/uav_bridge [device_id] [secret] [server_host] [server_tcp] [server_udp]
                   [px4_host] [px4_bind_port] [salt_hex] [px4_remote_port]
```

Ví dụ server ở máy khác và PX4 instance 1:

```bash
./build/uav_bridge uav01-sim sim-demo 192.168.1.10 8080 8081 127.0.0.1 14541 00112233445566778899aabbccddeeff 14581
```

### 3.4. Web client

```bash
cd user/client_c
make web
./build/uav_gcs_web --port 8088 --web web/index.html
```

Mở `http://127.0.0.1:8088`, kết nối server `127.0.0.1:8080`,
chọn nguồn/đích **Mô phỏng** để nhận nhánh `uav01-sim`.

> **Lưu ý:** server tự gửi `LAND` khi không còn USER nào xác thực trong 5 s
> (`user_loss_ms`). Cần kết nối web/client trước khi ARM hoặc TAKEOFF, nếu không
> UAV mô phỏng sẽ bị hạ cánh theo failsafe của server.

### 3.5. Hawkeye (tuỳ chọn)

Nếu dùng Hawkeye desktop-v0.5.0, patch hiển thị mốc mặt đất cho SIH rồi build:

```bash
cd esp32_drone/uav_bridge_px4_sitl
make HAWKEYE_DIR=/duong/dan/Hawkeye hawkeye-patch hawkeye-build hawkeye-install
```

Patch này chỉ sửa phần hiển thị land/ALT của Hawkeye; không thay đổi PX4 hay bridge.

## 4. Kiểm tra nhanh không cần PX4

`mock_server.py` là server v1 tối giản để test bridge (không cần PX4/Gazebo):

```bash
cd esp32_drone/uav_bridge_px4_sitl
python3 mock_server.py 18080 18081
# terminal khác
./build/uav_bridge uav01-sim sim-demo 127.0.0.1 18080 18081 127.0.0.1 14540 00112233445566778899aabbccddeeff 14580
```

Lệnh trong mock server: `arm`, `takeoff`, `land`, `rtl`, `mode <n>`,
`goto <lat> <lon> <alt_m>`, `mission`, `q`. Nếu dừng mock server, bridge coi
như mất PING và sau 3 s gửi RTL cục bộ (nếu đang armed).

## 5. Failsafe và giới hạn

- Server không còn USER 5 s hoặc UAV không PONG 4,5 s → server gửi `LAND` qua
  TCP; bridge thực hiện `MAV_CMD_NAV_LAND`.
- Bridge không nhận PING quá 3 s, hoặc server đóng TCP → gửi `RTL` cục bộ nếu
  PX4 đang armed, rồi thoát. Khởi động lại bridge sau khi server trở lại.
- Bridge hiện không tự reconnect sau khi mất TCP; server phải chạy trước bridge.
- `GOTO` cần PX4 armed, có GPS fix và đang ở trạng thái in-air; nếu chưa đủ
  điều kiện bridge trả ACK busy (12).
- Simulator từ chối ARM/DISARM khi chưa landed; ARM là toggle, `TAKEOFF` cần
  trạng thái đã ARM để giữ tương thích firmware ESP32.
- Tài khoản demo `uav01-sim / sim-demo` chỉ dùng cho mô phỏng; đổi tài khoản/
  salt/key nếu triển khai ra ngoài máy local.

## 6. Xử lý sự cố nhanh

| Dấu hiệu | Kiểm tra |
|---|---|
| `common/mavlink.h: No such file` | Chạy `make mavlink-headers` hoặc đặt `MAVLINK_INC` |
| `auth failed` | Server đã chạy; đúng `uav01-sim` / `sim-demo`; salt khớp `server/config/accounts.txt` |
| Bridge lên nhưng không có MAVLink từ PX4 | PX4 SITL đang chạy; offboard link bind 14540 / remote 14580; firewall local |
| `bind failed` / `Address already in use` | Cổng 14540 đã bị bridge/MAVSDK khác dùng; dùng instance PX4 khác |
| Bridge báo `UAV_ONLINE` nhưng telemetry toàn 0 | PX4 chưa gửi `GLOBAL_POSITION_INT/ATTITUDE`; bật link SIH/Gazebo hoặc kiểm tra instance |
| Lệnh trả status 12 | Chưa ARM, chưa landed, hoặc GOTO chưa có GPS/armed/in-air |
