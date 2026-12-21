# ESP32 phần cứng: lấy code, cấu hình, flash và kiểm tra trên web

Nhánh tích hợp: `codex/esp32-server-integration`.

```text
Trình duyệt → Web client C → Server ← TCP/UDP → ESP32
```

Bản tích hợp dùng phần cứng từ `dev/esp_drone/auth` tại commit `81dbd1a`, đồng bộ
thêm các thay đổi mới nhất từ `betaflight_sample_fake/sample_project` cho
`flight_control.*`, `state_estimator.*`, `components/flow_filter` và
`components/mathtools`: PID vòng vận tốc/vị trí, deadband giữ vị trí, yaw angle
hold, setpoint x/y, xoay vận tốc world→body, dùng vận tốc optical-flow trực tiếp
cho vòng velocity (EKF vẫn ước lượng x/y), accel bias tự động, khóa EKF flow và
sửa integral Mahony. Lớp giao tiếp server và cấp setpoint đồng bộ được giữ nguyên;
giữ nguyên GPIO motor và lời gọi điều khiển với dt 0,004 giây.

**Lần thử đầu tháo cánh quạt.** Bản này đã build bằng ESP-IDF 5.4.3 và kiểm thử giao tiếp server trên máy với trạng thái cảm biến giả lập; chưa xác nhận trên ESP32 vật lý.

## 1. Lấy nhánh tích hợp

Nếu đã có repository, lưu/commit công việc đang sửa trước khi chuyển nhánh:

```sh
git fetch origin
git switch codex/esp32-server-integration
git pull --ff-only origin codex/esp32-server-integration
```

Nếu chưa có repository, clone vào một thư mục riêng:

```sh
git clone --branch codex/esp32-server-integration https://github.com/Bminh2005/uav-survey-net.git uav-integration
cd uav-integration
```

Kiểm tra:

```sh
git branch --show-current
git log -1 --oneline
```

Nhánh phải là `codex/esp32-server-integration`. Không dùng `reset --hard` để xử lý thông báo có thay đổi cục bộ.

## 2. Chuẩn bị Wi-Fi và máy server

ESP32 dùng Wi-Fi 2,4 GHz. ESP32 và máy server phải truy cập được nhau qua mạng, ví dụ cùng router, không bị cô lập thiết bị/client isolation.

Lấy IP LAN máy server bằng `ipconfig` trên Windows hoặc `hostname -I` trên Linux. Hướng dẫn dùng ví dụ **192.168.1.10**: thay bằng IP thực tế.

ESP32 không được dùng `127.0.0.1`, IP localhost hoặc `host.wokwi.internal` làm địa chỉ server trên board thật.

Trên máy server, mở terminal Linux/WSL tại thư mục repository:

```sh
sudo apt update
sudo apt install -y build-essential libssl-dev
cd server
make
./bin/uav_server config/server.conf
```

Giữ terminal này chạy. Nếu server đã chạy trên đúng cổng, sử dụng tiến trình đó thay vì chạy thêm bản thứ hai.

| Thành phần | Giá trị mặc định |
| --- | --- |
| TCP kết nối, xác thực, lệnh và ACK | 8080 |
| UDP telemetry | 8081 |
| ID drone thật | uav01 |
| Tài khoản web demo | operator |
| Mật khẩu web demo | user-demo |

Máy server phải cho phép kết nối vào TCP 8080 và UDP 8081. Nếu dùng WSL2, đọc phần 11: chỉ mở được web trên Windows chưa chứng minh ESP32 truy cập được server trong WSL.

## 3. Mở project ESP-IDF

Mở **ESP-IDF Terminal**, chuyển vào thư mục `esp32_drone` của repository vừa lấy. Dùng ESP-IDF 5.4.3 như bản build đã kiểm tra, không dùng Arduino.

```sh
cd esp32_drone
idf.py -B build-server-hardware -D SDKCONFIG=build-server-hardware/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.hardware.defaults" menuconfig
```

Lệnh tạo cấu hình riêng trong `build-server-hardware`, tránh nhầm cấu hình Wokwi. Khi mở terminal mới, cần kích hoạt lại môi trường ESP-IDF.

## 4. Cấu hình Wi-Fi và server

Trong **UAV server connection**, cấu hình:

| Mục menuconfig | Giá trị |
| --- | --- |
| Use authenticated server instead of legacy UDP control | Bật [✓] |
| Network simulation only (no sensors or motors) | Tắt [ ] |
| Wi-Fi SSID | Tên Wi-Fi thực tế |
| Wi-Fi password | Mật khẩu Wi-Fi |
| Server IPv4 address or hostname | IP LAN server, ví dụ 192.168.1.10 |
| Server TCP port | 8080 |
| Server UDP port | 8081 |
| UAV account ID | uav01 |
| Default TAKEOFF height | 50 cm nếu giữ mặc định |

Tài khoản demo `uav01` dùng provisioned key mặc định 64 ký tự hex:

```text
a8c7e4367718f9fccebef091e67ee4e03c1d6b19ef1f404111e30b35384572b7
```

Đây là key của UAV, không phải mật khẩu đăng nhập web. Nếu đổi tài khoản/key trong `server/config/accounts.txt`, cấu hình firmware phải khớp. Không chạy hai board dùng cùng ID `uav01` trong lúc thử.

Lưu rồi thoát menuconfig. Chế độ server sử dụng Wi-Fi STA/DHCP; không cần sửa SSID/IP tĩnh hardcode trong phần UDP cũ của `main.c`.

## 5. Build và flash

```sh
idf.py -B build-server-hardware build
```

Xác định cổng board qua Device Manager trên Windows, ví dụ COM5:

```sh
idf.py -B build-server-hardware -p COM5 flash monitor
```

Thay COM5 bằng cổng thực tế. Linux có thể dùng `/dev/ttyUSB0`. Nếu công cụ chờ kết nối mà không nạp được, giữ BOOT khi đang kết nối rồi thả khi bắt đầu nạp. Thoát serial monitor bằng Ctrl+].

Giữ cánh quạt tháo rời trong phép thử kết nối và ARM/DISARM đầu tiên. Không flash nhầm bản network-only rồi coi số đo giả là dữ liệu cảm biến thật.

## 6. Kiểm tra log kết nối

Trên serial monitor, cần thấy:

```text
UAV_LINK: Authenticated as uav01; telemetry 20 Hz
```

Trên terminal server:

```text
[auth] role=1 id=uav01
```

Log Wi-Fi kết nối thành công chưa đủ: phải có xác thực thành công với server.

Nếu có `State Estimator Init Failed! System Halted.`, firmware dừng trước khi khởi động giao tiếp server. Bên phần cứng cần kiểm tra nguồn, dây và cảm biến. Chưa cần sửa server trong trường hợp này.

## 7. Chạy web client

Mở terminal Linux/WSL thứ hai tại thư mục repository:

```sh
cd user/client_c
make web
./build/uav_gcs_web --port 8088 --web web/index.html
```

Giữ terminal chạy và mở trình duyệt trên chính máy chạy web client:

```text
http://127.0.0.1:8088
```

HTTP backend hiện chỉ lắng nghe localhost. Không mở trực tiếp file HTML thay cho backend này.

Điền biểu mẫu:

| Trường | Giá trị |
| --- | --- |
| IP | 127.0.0.1 nếu server và web backend cùng máy Linux/WSL; nếu khác máy, dùng IP LAN server |
| Cổng | 8080 |
| Tài khoản | operator |
| Mật khẩu | user-demo |

Bấm **Kết nối**. Server xuất hiện thêm:

```text
[auth] role=2 id=operator
```

Role 1 là UAV; role 2 là USER/web. Hai kết nối này độc lập.

## 8. Chọn đúng nhánh trên web

Chọn cả hai mục:

```text
Nguồn hiển thị → ESP32 thật — uav01
Gửi lệnh tới   → ESP32 thật
```

Chọn đích gửi lệnh sẽ chuyển nguồn hiển thị theo đích đó. Đổi riêng nguồn hiển thị không tự đổi đích gửi lệnh. Mặc định là **Mô phỏng**; sau khi tải lại trang hoặc kết nối lại phải kiểm tra lại lựa chọn. Không cần bật PX4 để thử riêng board thật.

## 9. Kiểm tra telemetry rồi thử lệnh

Trước khi ARM:

1. Dòng ESP32 thật có telemetry, không còn báo chưa có dữ liệu.
2. Nghiêng nhẹ board, kiểm tra roll/pitch thay đổi.
3. Thay đổi khoảng cách cảm biến độ cao, kiểm tra số đo độ cao.
4. Quan sát dữ liệu cập nhật liên tục trong vài chục giây.

Firmware chưa cung cấp GPS. Vị trí optical-flow local (`x_cm`/`y_cm`) được gửi trong
4 byte reserved của telemetry kèm flags bit4; radar hiển thị `LOCAL POS`. `lat/lon`
GPS và cờ GPS-fix vẫn để trống, không giả vị trí local thành GPS. Telemetry cũng gửi
điện áp pin (`battery_mv`, client quy đổi 1S/3S) và RSSI Wi-Fi.
Quy ước vị trí local: `+x` = tiến, `+y` = phải; `vx/vy` đưa vào vòng điều khiển
vận tốc là vận tốc optical-flow đã xoay sang world frame, còn `x/y` vẫn lấy từ EKF
vị trí 2D.

Khi đã tháo cánh:

1. Bấm ARM một lần.
2. Kiểm tra ACK của ESP32 thật trả OK và telemetry chuyển sang armed.
3. Bấm ARM lần nữa để DISARM.
4. Kiểm tra telemetry disarmed và motor dừng.

ARM là toggle: đang tắt thì bật, đang bật thì tắt; tránh bấm liên tục. Theo hành vi DISARM của client phần cứng gốc, toggle khi đang armed có thể tắt motor cả lúc đang bay.

Phím **Space** thực hiện ARM/DISARM như nút trên web, theo đích đang chọn. Mỗi lần nhấn gửi một lệnh; giữ phím không gửi lặp. Phím tắt không chạy khi đang nhập liệu, chưa xác thực hoặc đang calib.

Không cần TAKEOFF để xác nhận kết nối. ACK OK chỉ xác nhận chấp nhận lệnh, không chứng minh đã hoàn thành bay hoặc hạ cánh.

## 10. Khả năng và xử lý lỗi

Phần giao tiếp giữ phiên TCP khi một mẫu UDP gửi thất bại và thử mẫu kế tiếp ở nhịp 20 Hz. UDP dùng socket không chặn để không làm chậm heartbeat/ACK. Lỗi TCP tạm thời EAGAIN/EWOULDBLOCK/EINTR được xử lý lại trong giới hạn thời gian; lỗi thật, đóng socket, frame sai hoặc hết heartbeat vẫn kết thúc phiên.

Nếu còn ngắt lặp, lấy serial log từ `Authenticated as uav01` đến `Session ended: ...` và log server cùng thời điểm. Ví dụ `UDP telemetry send failed errno=... dropped=...; TCP retained` nghĩa là lỗi gửi telemetry, còn TCP được giữ; cần kiểm tra UDP/firewall/tải Wi-Fi riêng. Log `Session ended: server closed TCP`, `server heartbeat timeout` hoặc `Wi-Fi IP changed` chỉ rõ nhánh cần kiểm tra tiếp. Không tăng timeout hay tắt failsafe phần cứng để che lỗi.

Hỗ trợ ARM/DISARM, TAKEOFF, LAND, HOLD. GPS GOTO, RTL, waypoint và mode khác chưa có triển khai phần cứng, trả lỗi không hỗ trợ. Có lệnh CMD_CALIB (0x18) cho calib gyro khi DISARM; reset/PID tuning chưa được thêm vào giao thức server.

LAND ánh xạ trình tự của client phần cứng: 30 bước trong 3 giây giảm setpoint đến 5 cm, chờ 0,5 giây rồi disarm. Trạng thái landed ở đây là hoàn tất trình tự, không phải tín hiệu tiếp đất độc lập.

**Failsafe hạ cánh tại chỗ:** khi đang armed, nếu mất TCP (server đóng/ngắt kết nối, Wi-Fi mất), PING từ server thưa quá `LINK_WEAK_MS` (4,5 s; tương đương ~2 PING liên tiếp bị lỡ với mặc định server 2 s) hoặc quá 500 ms không có cập nhật liên kết, firmware bắt đầu trình tự LAND tại độ cao ước lượng hiện tại (giảm setpoint 3 s đến 5 cm, chờ 0,5 s rồi disarm), không cắt động cơ ngay. Khi đang disarmed thì failsafe không tác động. Server cũng tự gửi `CMD_LAND` qua TCP khi không còn user (`user_loss_ms`, mặc định 5 s) hoặc UAV không trả PONG quá `pong_loss_ms` (mặc định 4,5 s). Nếu đổi `ping_ms` phía server khác 2000 ms cần chỉnh `LINK_WEAK_MS`/`pong_loss_ms` tương ứng.

| Dấu hiệu | Kiểm tra |
| --- | --- |
| Không vào Wi-Fi | SSID/password, 2,4 GHz, tín hiệu |
| Có Wi-Fi nhưng Disconnected; retry... | IP server, server đang chạy, TCP 8080 và firewall |
| Không xác thực | ID uav01 và provisioned key khớp tài khoản server |
| Xác thực thành công nhưng không có telemetry trên web | UDP 8081, firewall/WSL, nguồn hiển thị |
| UAV offline | Đúng nhánh, đúng ID, ESP32 còn kết nối |
| Log gửi lệnh targets=SIM | Chuyển Gửi lệnh tới sang ESP32 thật |
| ERR_BUSY | Trạng thái không cho phép lệnh, ví dụ TAKEOFF chưa ARM |
| RTL/GOTO trả không hỗ trợ | Giới hạn firmware hiện tại |

Không chạy đồng thời bộ nhận điều khiển UDP 8888 với điều khiển server. Tắt tùy chọn server để dùng lại đường UDP gốc. Các task debug/tuning UDP cũ chỉ được build khi tắt server control; ở chế độ server chúng bị loại để tránh chiếm Wi-Fi/làm mất telemetry UDP.

## 11. Nếu server chạy Windows + WSL2

Trên Windows 11 22H2 trở lên, có thể dùng mirrored networking để ESP32 truy cập WSL từ LAN. Chỉnh `%UserProfile%\.wslconfig`, thêm/cập nhật phần `[wsl2]` hiện có, không ghi đè các cấu hình khác:

```ini
[wsl2]
networkingMode=mirrored
```

Lưu công việc đang chạy trong WSL rồi chạy PowerShell:

```powershell
wsl --shutdown
```

Lệnh dừng các tiến trình WSL. Mở lại WSL và chạy lại server/web backend sau đó.

Chạy một lần trong PowerShell **Run as Administrator**, mở hai cổng cần dùng:

```powershell
New-NetFirewallRule -DisplayName "UAV TCP 8080" -Direction Inbound -Action Allow -Protocol TCP -LocalPort 8080
New-NetFirewallRule -DisplayName "UAV UDP 8081" -Direction Inbound -Action Allow -Protocol UDP -LocalPort 8081

New-NetFirewallHyperVRule -Name "UAV-TCP-8080" -DisplayName "UAV TCP 8080" -Direction Inbound -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 8080 -Action Allow
New-NetFirewallHyperVRule -Name "UAV-UDP-8081" -DisplayName "UAV UDP 8081" -Direction Inbound -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol UDP -LocalPorts 8081 -Action Allow
```

Nếu rule đã tồn tại, kiểm tra rule cũ thay vì tạo lặp lại. Nếu Windows không hỗ trợ mirrored, cần bố trí máy Linux có IP LAN truy cập được hoặc cấu hình đường mạng riêng cho cả TCP và UDP; chuyển tiếp mỗi TCP không giải quyết telemetry UDP.

Tham khảo [Microsoft: WSL mirrored mode networking](https://learn.microsoft.com/windows/wsl/networking#mirrored-mode-networking).

## Mô phỏng PX4 SITL

Bridge PX4 nằm ở [uav_bridge_px4_sitl/README.md](uav_bridge_px4_sitl/README.md).
Bridge xuất hiện với server như UAV `uav01-sim`, bind UDP 14540 và chủ động gửi
heartbeat tới PX4 SITL ở UDP 14580. Cần chạy server trước bridge; sau đó có thể
chạy PX4 SIH/Gazebo, web client và chọn nguồn **Mô phỏng**. Mock server để test
riêng bridge nằm cùng thư mục.

## Tệp liên quan

- `main/uav_link.c`: Wi-Fi, xác thực, phiên TCP, ACK, heartbeat, telemetry UDP.
- `main/hardware_network.c`: ánh xạ lệnh và đóng gói telemetry từ trạng thái phần cứng.
- `main/main.c`: vòng stabilizer gốc, lấy setpoint đồng bộ khi dùng server.
- `main/network_main.c`: chế độ network-only, không chạy motor.
- `sdkconfig.hardware.defaults`: chọn build phần cứng với điều khiển server.
- [SERVER_CONNECTION.md](SERVER_CONNECTION.md): ghi chú kiến trúc và phạm vi tích hợp.

## Calib gyro từ web C

Cập nhật đồng bộ server, web client C và firmware từ nhánh tích hợp. Server/web cũ chưa nhận CMD_CALIB; chỉ flash firmware mới là chưa đủ.

1. Server: pull nhánh tích hợp, `cd server`, `make`, chạy lại `./bin/uav_server config/server.conf`.
2. Web C: pull, `cd user/client_c`, `make web`, chạy lại `./build/uav_gcs_web --port 8088 --web web/index.html`, tải lại trang.
3. ESP32: pull, build và flash lại bằng cấu hình phần cứng như các bước trên.
4. Chọn **Nguồn hiển thị: ESP32 thật** và **Gửi lệnh tới: ESP32 thật**. DISARM, đặt drone cố định và giữ yên.
5. Bấm **Calib gyro** và chờ ACK hoàn tất. Nút bị khóa khi đang ARM, không có telemetry mới hoặc đang calib. Không chạy motor trong lúc calib.

CMD_CALIB dùng opcode 0x18, payload rỗng và chỉ nhánh thật. Firmware gọi nguyên hàm `state_estimator_calibrate_gyro()` bằng worker riêng; heartbeat và telemetry vẫn chạy. ACK OK chỉ gửi khi hàm trả ESP_OK; ERR_INTERNAL báo hàm calib thất bại/timeout, ERR_BUSY khi đang ARM hoặc đang có calib khác. Không coi ACK OK là kết quả kiểm định độ chính xác cảm biến: vẫn phải giữ drone yên và kiểm tra số đo sau calib.

Web có hai đích: **Mô phỏng** và **ESP32 thật**, mặc định Mô phỏng; không có chế độ gửi đồng thời. Chọn Mô phỏng sẽ chuyển sang nguồn mô phỏng và khôi phục toàn bộ RTL, AUTO/HOLD/MANUAL, GOTO bằng radar, nút di chuyển/độ cao, phím tắt và waypoint. Chọn ESP32 thật sẽ chuyển nguồn thật và ẩn các điều khiển nâng cao, giữ ARM/DISARM, TAKEOFF, LAND và calib. Nhãn **Đích** cho biết nơi nhận lệnh. Đổi riêng nguồn hiển thị không tự đổi đích.

LED xanh GPIO2 nháy 2 lần khi ESP32 xác thực server thành công (nếu đang DISARM thì reset trạng thái ước lượng, không reboot MCU) và nháy 3 lần khi nhận lệnh CMD_CALIB hợp lệ.

## Một client điều khiển cho mỗi drone

Server cấp quyền cho phiên USER TCP đầu tiên xếp gửi thành công một lệnh điều khiển hợp lệ tới drone. Nhánh thật và mô phỏng có người giữ quyền riêng. Các phiên khác vẫn nhận telemetry, trạng thái và lịch sử; lệnh điều khiển bị trả ACK ERR_UNAUTHORIZED (3) và không chuyển tới drone.

Quyền giữ tới khi phiên USER TCP ngắt/timeout, hoặc UAV của nhánh đó ngắt kết nối. Kết nối lại cùng tài khoản không tự chiếm quyền của phiên khác. Sau khi người điều khiển mất kết nối, người khác có thể nhận quyền bằng lệnh tiếp theo; nếu không có người tiếp nhận trong user_loss_ms thì server gửi LAND failsafe cho nhánh đó, kể cả vẫn còn người xem telemetry. Lệnh failsafe nội bộ không bị khóa bởi quyền USER.

Web backend C hiện chia sẻ một phiên TCP giữa các tab của cùng backend: các tab đó được server coi là một client. Muốn thử hai client độc lập, chạy hai web backend ở hai máy hoặc hai cổng khác nhau rồi kết nối riêng. Đóng tab trình duyệt không nhất thiết đóng phiên TCP của backend; dùng Ngắt hoặc dừng backend để nhả quyền. LAND đã được mở lại cho ESP32 thật trên web; lần thay đổi quyền này không sửa firmware phần cứng.