# Slide thuyết trình nhóm — UAV Survey Net

## Bản gộp hoàn chỉnh

- `UAV_Survey_Net_group_slides.pptx`: 28 slide theo template HUST, gồm hệ thống/server, firmware ESP32 và client C99.
- `UAV_Survey_Net_group_slides.pdf`: bản PDF để xem/thuyết trình nhanh.

Cấu trúc:

1. Title + Nội dung trình bày
2. I. Tổng quan hệ thống (2 nhánh, kiến trúc toàn hệ thống)
3. II. Giao thức tầng ứng dụng (khung v1, xác thực/phiên, lệnh & ACK)
4. III. Server & Bridge (epoll/CSV, bridge PX4, timeout & failsafe)
5. IV. Firmware ESP32 (tác vụ, cảm biến, bộ lọc, điều khiển, TCP/UDP, telemetry, khó khăn)
6. V. Client C99 (kiến trúc, framing, xác thực, 2 nhánh, telemetry/opcode, vòng chọn 50 ms, web UI)
7. VI. Kiểm thử & Demo SIM
8. VII. Kết luận + End slide

Slide title còn các chỗ trống để điền: `[số nhóm]`, `[mã lớp]`, `[tên thành viên]`.

## Dựng lại

Yêu cầu: `python-pptx` và file `esp32_firmware/slides.pptx` (nguồn phần firmware).

```bash
cd slides
python3 build_group_pptx.py
```

Các file đầu vào tham khảo:

- `Slide_he_thong_va_server_UAV.pptx`: bản hệ thống/server gốc.
- `Slide_Giao_thuc_Client_C.pptx`: bản client C99 gốc.
- `esp32_firmware/slides.pptx`: bản firmware gốc (vẫn giữ nguyên).
