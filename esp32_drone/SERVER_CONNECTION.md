# Kết nối bản phần cứng với server

Bản phần cứng lấy từ `dev/esp_drone/auth`, commit `81dbd1a`. Các file `flight_control.*`, `state_estimator.*`, `relay_autotune.h` và toàn bộ `components/` giữ nguyên nội dung nhánh này. Không đổi PID, bộ lọc, GPIO motor hoặc nhịp/thuật toán của `flight_control_step()`.

## Build ESP-IDF

Mở ESP-IDF terminal tại `esp32_drone`:

```sh
idf.py -B build-server-hardware -D SDKCONFIG=build-server-hardware/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.hardware.defaults" menuconfig
idf.py -B build-server-hardware build
```

Trong **UAV server connection**, tắt **Network simulation only**, bật **Use authenticated server instead of legacy UDP control**. Cấu hình SSID/password Wi-Fi, IP LAN máy server, TCP 8080, UDP 8081, ID `uav01` và provisioned key khớp server. Không dùng `host.wokwi.internal` trên board thật. Chế độ server dùng Wi-Fi STA/DHCP; không dùng IP tĩnh/SSID hardcode của đường UDP cũ.

Flash chỉ khi bên phần cứng đã kiểm tra cấu hình:

```sh
idf.py -B build-server-hardware -p COM5 flash monitor
```

Thay COM5 bằng cổng thực tế. Không flash tự động trong quá trình tích hợp này. Mặc định project vẫn là network-only cho thử mạng; build phần cứng phải chọn cấu hình trên.

## Điểm nối

`uav_link.c` thực hiện xác thực, kết nối lại, heartbeat, ACK TCP và telemetry UDP 80 byte. `hardware_network.c` ánh xạ lệnh sang `drone_setpoint_t`; vòng stabilizer lấy bản chụp setpoint có khóa rồi gọi chính bộ điều khiển gốc. Task mạng không gọi motor/PID. Không chạy đồng thời bộ nhận điều khiển UDP 8888 với điều khiển server, tránh hai nguồn ghi đè setpoint. Tắt lựa chọn server để dùng lại đường UDP gốc.

Lệnh hỗ trợ: ARM toggle (chỉ ARM tại mặt đất; nếu đã armed thì DISARM như client phần cứng gốc, kể cả đang bay); TAKEOFF đặt thẳng độ cao cấu hình (mặc định 50 cm); HOLD giữ vị trí local hiện tại; LAND dùng trình tự tương đương `drone_control.py` (30 bước/3 giây giảm setpoint đến 5 cm, chờ 0,5 giây rồi disarm). Đây là ACK chấp nhận lệnh, không phải xác nhận hoàn thành bay/hạ cánh. Telemetry landed biểu thị trình tự disarm đã kết thúc, không phải tín hiệu tiếp đất độc lập.

Đèn LED xanh GPIO2 chỉ báo trạng thái: nháy 2 lần khi xác thực với server thành công (kèm reset trạng thái ước lượng, chỉ khi đang DISARM, không reboot MCU); nháy 3 lần khi nhận lệnh CMD_CALIB hợp lệ.

Failsafe mất liên kết khi đang armed: mất TCP/Wi-Fi, PING thưa quá `LINK_WEAK_MS` (4,5 s), hoặc quá `FAILSAFE_TIMEOUT_MS` (500 ms) không có cập nhật liên kết sẽ bắt đầu LAND tại độ cao ước lượng hiện tại (giảm setpoint 3 s đến 5 cm, chờ 0,5 s rồi disarm), không disarm cắt động cơ ngay. Server cũng tự gửi `CMD_LAND` qua TCP khi không còn USER (`user_loss_ms`) hoặc không nhận PONG quá `pong_loss_ms` (mặc định 4,5 s; ping mặc định 2 s nên tương đương ~2 PING/PONG liên tiếp bị lỡ). Khi đang disarmed failsafe không tác động.

Không ánh xạ GPS GOTO/RTL/waypoint sang tọa độ local optical-flow: các lệnh này trả lỗi không hỗ trợ. Có lệnh CMD_CALIB (0x18) cho calib gyro khi DISARM; reset/PID tuning chưa được thêm vào giao thức server. Các task telemetry/debug/tuning UDP gốc chỉ được build khi tắt `CONFIG_UAV_SERVER_CONTROL`; ở chế độ server chúng bị loại để tránh chiếm Wi-Fi/CPU và làm mất telemetry UDP.

Web/server mặc định chỉ gửi mô phỏng. Muốn kiểm tra board `uav01`, phải chọn **chỉ thật** rõ ràng; kiểm tra nhận lệnh khi tháo cánh trước. Không có GPS thì `lat/lon` và cờ GPS-fix để trống; vị trí optical-flow local được gửi trong reserved (`x_cm`/`y_cm`, flags bit4) và client hiển thị `LOCAL POS`, không giả làm GPS. Telemetry cũng gửi `battery_mv` và RSSI Wi-Fi.

## Kiểm tra

Build ESP-IDF và các kiểm thử trên máy chỉ xác nhận biên dịch, framing, xác thực, ACK, telemetry và ánh xạ setpoint. Kiểm thử host dùng trạng thái cảm biến giả lập, không chứng minh khả năng bay hoặc hành vi trên ESP32 vật lý. Cần bên phần cứng xác nhận trên board trước khi vận hành.
