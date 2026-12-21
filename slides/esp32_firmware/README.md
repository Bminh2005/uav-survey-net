# Slide báo cáo firmware ESP32

- `slides.html`: bộ 11 slide theo template HUST (title, nội dung, end).
- `slides.pptx`: bản PowerPoint native (text/shape/bảng chỉnh sửa được).
- `build_pptx.py`: script dựng PPTX bằng `python-pptx` (cần `pip install python-pptx`).
- `hust-slide.css`: CSS gốc của template.
- `firmware-slides.css`: layout bổ sung cho sơ đồ, bảng và thẻ nội dung.
- `assets/`: ảnh nền HUST.
- `build_pdf.py`: script xuất PDF bằng Chromium headless.

Xuất lại PDF:

```bash
python3 build_pdf.py slides.html slides.pdf
```

Xuất lại PPTX:

```bash
python3 build_pptx.py
```
