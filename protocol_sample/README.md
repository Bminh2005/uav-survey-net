# ESP-IDF protocol_sample

Project ESP32 độc lập, sao chép từ phần ESP-IDF đã dùng thử kết nối server bằng Wokwi. Không phải Arduino, không phải bridge PX4. Bao gồm toàn bộ source mạng, ứng dụng, điều khiển, ước lượng trạng thái và driver cảm biến đang có trong `esp32_drone`; không thay đổi firmware gốc.

## Build và chạy thử mạng

Mở ESP-IDF terminal (bản gốc dùng ESP-IDF 5.4.3), chuyển vào thư mục này:

```sh
idf.py set-target esp32
idf.py menuconfig
idf.py build
```

Trong **UAV server connection**, giữ **Network simulation only** bật cho Wokwi. Đặt Wi-Fi, địa chỉ server, TCP 8080, UDP 8081, device ID và provisioned key khớp tài khoản UAV bên server. Mặc định Wi-Fi `Wokwi-GUEST`, server `host.wokwi.internal`, ID `uav01`. Key mặc định chỉ dùng demo. Wokwi cần gateway có thể truy cập server của bạn. Chạy Wokwi với `diagram.json` và `wokwi.toml` của project này sau khi build.

Trên ESP32 vật lý, chọn SSID/password Wi-Fi thật và địa chỉ LAN của máy chạy server, rồi:

```sh
idf.py -p COM5 flash monitor
```

Thay COM5 bằng cổng của board. Có thể giữ Network simulation only bật để kiểm tra mạng trên board mà không chạy motor.

## Điểm nối với phần cứng

- `main/uav_link.c`: Wi-Fi STA, TCP, xác thực, PING/PONG, nhận lệnh, gửi ACK, token phiên và telemetry UDP. Giữ định dạng giao thức khi tích hợp.
- `main/uav_link.h`: giao diện callback cho ứng dụng. `uav_command()` nhận loại lệnh/payload và trả mã ACK; `uav_telemetry()` điền payload 52 byte; `uav_link_alive()` báo trạng thái liên kết.
- `main/main.c`: hiện thực các callback, quản lý setpoint có khóa đồng bộ và task điều khiển. Callback mạng chỉ cập nhật yêu cầu; không đặt thao tác motor chậm vào task mạng.
- `main/state_estimator.*`: đọc cảm biến, hợp nhất trạng thái, calib gyro tự động khi khởi tạo phần cứng.
- `main/flight_control.*`: bộ điều khiển và ngõ ra motor đang có.
- `components/`: driver MPU6500, PMW3901, VL53L0X và các bộ lọc/toán học.

Để dùng cảm biến/motor, bên drone phải đối chiếu và chỉnh chân GPIO, bus, chiều cảm biến, hệ số điều khiển và phần cứng thực tế trong bản mẫu này, rồi tắt **Network simulation only** bằng menuconfig. Các tệp `.c`/`.h` đi kèm là điểm xuất phát tích hợp; chưa xác nhận bay trên board của bên nhận. Kiểm tra cảm biến và ngõ ra motor khi tháo cánh trước khi thử vận hành.

## Chức năng hiện có và giới hạn

- TCP frame: header 12 byte, magic `0xBEEF`, version 1, big-endian; challenge/auth, session token, ACK và heartbeat theo server hiện tại.
- UDP telemetry: header 12 + token 16 + payload 52 = 80 byte.
- Ứng dụng hỗ trợ ARM toggle, TAKEOFF mặc định 50 cm, LAND, SET_MODE HOLD. GPS GOTO, RTL, mission và các mode còn lại chưa được hiện thực trong ứng dụng ESP32 này: trả lỗi không hỗ trợ, không giả báo thành công.
- Giao tiếp nhận opcode CMD_CALIB (0x18). Ứng dụng mẫu network-only chưa hiện thực calib từ xa và trả lỗi không hỗ trợ; bản phần cứng tích hợp tại esp32_drone có worker calib gyro riêng. Hàm calib nội bộ trong state estimator của mẫu vẫn giữ nguyên.
- Chế độ network-only sinh trạng thái thử, không điều khiển motor và không phải mô phỏng vật lý PX4. Dữ liệu GPS chưa có thì để trống và không bật cờ GPS-fix.
- Device ID mặc định `uav01` vào nhánh thật của server; lệnh mặc định của web/server hiện chỉ tới nhánh mô phỏng. Khi thử mẫu này, chọn đúng nhánh theo tài khoản đã cấu hình; không chạy trùng ID với board thật. Nhánh mô phỏng dùng ID/key tương ứng trong cấu hình server.

Chỉ source và cấu hình được đưa lên Git; build, sdkconfig cục bộ và managed_components được bỏ qua.
