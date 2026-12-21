#!/usr/bin/env python3
"""Build a native, editable PPTX version of the ESP32 firmware report."""

from pathlib import Path

from lxml import etree
from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_SHAPE
from pptx.enum.text import MSO_ANCHOR, MSO_AUTO_SIZE, PP_ALIGN
from pptx.oxml.ns import qn
from pptx.util import Emu, Pt

ROOT = Path(__file__).resolve().parent
ASSETS = ROOT / "assets"
OUTPUT = ROOT / "slides.pptx"

PX_EMU = 9525  # 96 dpi: 1 px = 1/96 inch

FONT = "Arial"
MONO = "Consolas"
WHITE = RGBColor(0xFF, 0xFF, 0xFF)
HUST_RED = RGBColor(0xCE, 0x16, 0x28)
HUST_DARK = RGBColor(0xA6, 0x10, 0x1F)
INK = RGBColor(0x11, 0x18, 0x27)
MUTED = RGBColor(0x4B, 0x55, 0x63)
GRAY = RGBColor(0x6B, 0x72, 0x80)
LINE = RGBColor(0xE5, 0xE7, 0xEB)
PINK_BG = RGBColor(0xFF, 0xF6, 0xF7)
SOFT_RED = RGBColor(0xFF, 0xF1, 0xF2)
PINK_LINE = RGBColor(0xFE, 0xCD, 0xD3)
BLUE_BG = RGBColor(0xEF, 0xF6, 0xFF)


def X(px):
    return Emu(int(round(px * PX_EMU)))


def F(px):
    return Pt(px * 0.75)


def new_prs():
    prs = Presentation()
    prs.slide_width = X(1280)
    prs.slide_height = X(720)
    return prs


def add_slide(prs, background):
    slide = prs.slides.add_slide(prs.slide_layouts[6])
    slide.shapes.add_picture(str(ASSETS / background), 0, 0, X(1280), X(720))
    return slide


def add_text(slide, x, y, w, h, paras, *, size_px=19, bold=False, color=INK,
             font=FONT, align=PP_ALIGN.LEFT, anchor=MSO_ANCHOR.TOP,
             line_spacing=1.08, space_after=0, margins=(0, 0, 0, 0), wrap=True):
    box = slide.shapes.add_textbox(X(x), X(y), X(w), X(h))
    tf = box.text_frame
    tf.word_wrap = wrap
    tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.vertical_anchor = anchor
    tf.margin_left = X(margins[0])
    tf.margin_top = X(margins[1])
    tf.margin_right = X(margins[2])
    tf.margin_bottom = X(margins[3])
    if isinstance(paras, str):
        paras = [paras]
    for i, para in enumerate(paras):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.alignment = align
        p.line_spacing = line_spacing
        p.space_after = Pt(space_after)
        runs = [(para, {})] if isinstance(para, str) else para
        for text, opt in runs:
            r = p.add_run()
            r.text = text
            r.font.name = opt.get("font", font)
            r.font.size = F(opt.get("size_px", size_px))
            r.font.bold = opt.get("bold", bold)
            r.font.italic = opt.get("italic", False)
            r.font.color.rgb = opt.get("color", color)
    return box


def add_rect(slide, x, y, w, h, *, fill=WHITE, line=None, radius=False, line_width=0.75):
    shape = slide.shapes.add_shape(
        MSO_SHAPE.ROUNDED_RECTANGLE if radius else MSO_SHAPE.RECTANGLE,
        X(x), X(y), X(w), X(h),
    )
    if radius:
        shape.adjustments[0] = 0.08
    shape.fill.solid()
    shape.fill.fore_color.rgb = fill
    if line is None:
        shape.line.fill.background()
    else:
        shape.line.color.rgb = line
        shape.line.width = Pt(line_width)
    shape.shadow.inherit = False
    style = shape._element.find(qn("p:style"))
    if style is not None:
        shape._element.remove(style)
    return shape


def add_callout(slide, x, y, w, h, runs, *, size_px=16, pad=14):
    add_rect(slide, x, y, w, h, fill=PINK_BG)
    add_rect(slide, x, y, 5, h, fill=HUST_RED)
    add_text(slide, x + pad, y + 2, w - pad - 8, h - 4, runs, size_px=size_px,
             anchor=MSO_ANCHOR.MIDDLE, line_spacing=1.05)


def add_node(slide, x, y, w, h, title, sub, *, soft=False, dark=False,
             title_px=19, sub_px=15, pad_x=15):
    shape = add_rect(
        slide, x, y, w, h,
        fill=PINK_BG if soft else (RGBColor(0xF9, 0xFA, 0xFB) if dark else WHITE),
        line=PINK_LINE if soft else LINE,
        radius=True,
    )
    add_rect(slide, x, y + 3, 5, max(4, h - 6), fill=INK if dark else HUST_RED)
    tf = shape.text_frame
    tf.word_wrap = True
    tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    tf.margin_left = X(pad_x)
    tf.margin_right = X(9)
    tf.margin_top = X(3)
    tf.margin_bottom = X(3)
    p = tf.paragraphs[0]
    p.alignment = PP_ALIGN.LEFT
    p.line_spacing = 1.02
    r = p.add_run()
    r.text = title
    r.font.name = FONT
    r.font.size = F(title_px)
    r.font.bold = True
    r.font.color.rgb = INK
    p2 = tf.add_paragraph()
    p2.alignment = PP_ALIGN.LEFT
    p2.line_spacing = 1.02
    r2 = p2.add_run()
    r2.text = sub
    r2.font.name = FONT
    r2.font.size = F(sub_px)
    r2.font.color.rgb = MUTED
    return shape


def add_arrow_down(slide, x, y, w=22, h=22):
    add_text(slide, x, y, w, h, "↓", size_px=22, bold=True, color=HUST_RED,
             align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)


def add_arrow_right(slide, x, y, w=30, h=30):
    add_text(slide, x, y, w, h, "→", size_px=30, bold=True, color=HUST_RED,
             align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)


def add_chip(slide, x, y, w, h, text, *, size_px=14.5):
    shape = add_rect(slide, x, y, w, h, fill=PINK_BG, line=PINK_LINE, radius=True)
    tf = shape.text_frame
    tf.word_wrap = False
    tf.margin_left = X(7)
    tf.margin_right = X(7)
    tf.margin_top = X(1)
    tf.margin_bottom = X(1)
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    p = tf.paragraphs[0]
    p.alignment = PP_ALIGN.CENTER
    r = p.add_run()
    r.text = text
    r.font.name = FONT
    r.font.size = F(size_px)
    r.font.bold = True
    r.font.color.rgb = RGBColor(0x7F, 0x1D, 0x1D)


def add_chain(slide, x, y, labels, *, height=33):
    widths = [max(58, 8.6 * len(t) + 22) for t in labels]
    cx = x
    for i, (label, w) in enumerate(zip(labels, widths)):
        add_chip(slide, cx, y, w, height, label, size_px=14)
        cx += w
        if i != len(labels) - 1:
            add_arrow_right(slide, cx - 1, y + 1, 24, height - 2)
            cx += 23


def add_num_item(slide, x, y, w, num, runs, *, h=76, size_px=17.5):
    badge = slide.shapes.add_shape(MSO_SHAPE.OVAL, X(x), X(y + 2), X(30), X(30))
    badge.fill.solid()
    badge.fill.fore_color.rgb = HUST_RED
    badge.line.fill.background()
    badge.shadow.inherit = False
    style = badge._element.find(qn("p:style"))
    if style is not None:
        badge._element.remove(style)
    tf = badge.text_frame
    tf.margin_left = tf.margin_right = tf.margin_top = tf.margin_bottom = 0
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    p = tf.paragraphs[0]
    p.alignment = PP_ALIGN.CENTER
    r = p.add_run()
    r.text = str(num)
    r.font.name = FONT
    r.font.size = F(15.5)
    r.font.bold = True
    r.font.color.rgb = WHITE
    add_text(slide, x + 40, y, w - 40, h, [runs], size_px=size_px,
             line_spacing=1.1, space_after=0)


def _no_style_table(table):
    tbl = table._tbl
    tblPr = tbl.tblPr
    tblPr.set("firstRow", "0")
    tblPr.set("bandRow", "0")
    for el in list(tblPr):
        if el.tag == qn("a:tableStyleId"):
            tblPr.remove(el)
    style = etree.SubElement(tblPr, qn("a:tableStyleId"))
    style.text = "{2D5ABB26-0587-4C30-8999-92F81FD0307C}"


def _bottom_border(cell, hex_color, width_pt=0.75):
    tcPr = cell._tc.get_or_add_tcPr()
    old = tcPr.find(qn("a:lnB"))
    if old is not None:
        tcPr.remove(old)
    ln = etree.Element(qn("a:lnB"))
    ln.set("w", str(int(width_pt * 12700)))
    ln.set("cap", "flat")
    ln.set("cmpd", "sng")
    ln.set("algn", "ctr")
    fill = etree.SubElement(ln, qn("a:solidFill"))
    clr = etree.SubElement(fill, qn("a:srgbClr"))
    clr.set("val", hex_color)
    dash = etree.SubElement(ln, qn("a:prstDash"))
    dash.set("val", "solid")
    tcPr.insert(0, ln)


def add_table(slide, x, y, w, col_widths, row_heights, rows, *,
              font_px=15, header_px=15, bold_first_col=False):
    nrows, ncols = len(rows), len(rows[0])
    shape = slide.shapes.add_table(nrows, ncols, X(x), X(y), X(w), X(sum(row_heights)))
    table = shape.table
    _no_style_table(table)
    for i, cw in enumerate(col_widths):
        table.columns[i].width = X(cw)
    for i, rh in enumerate(row_heights):
        table.rows[i].height = X(rh)
    for r, row in enumerate(rows):
        for c, value in enumerate(row):
            cell = table.cell(r, c)
            cell.margin_left = X(8)
            cell.margin_right = X(8)
            cell.margin_top = X(3)
            cell.margin_bottom = X(3)
            cell.vertical_anchor = MSO_ANCHOR.MIDDLE if r == 0 else MSO_ANCHOR.TOP
            cell.fill.solid()
            cell.fill.fore_color.rgb = SOFT_RED if r == 0 else WHITE
            tf = cell.text_frame
            tf.word_wrap = True
            p = tf.paragraphs[0]
            p.text = value
            p.line_spacing = 1.0
            for run in p.runs:
                run.font.name = FONT
                run.font.size = F(header_px if r == 0 else font_px)
                run.font.bold = r == 0 or (bold_first_col and c == 0)
                run.font.color.rgb = HUST_DARK if r == 0 else INK
            _bottom_border(cell, "CE1628" if r == 0 else "E5E7EB",
                           1.5 if r == 0 else 0.75)
    return table


def add_header(slide, title, number):
    add_text(slide, 44, 0, 1192, 64, title, size_px=27, bold=True, color=WHITE,
             anchor=MSO_ANCHOR.MIDDLE)
    add_text(slide, 1160, 680, 100, 24, str(number), size_px=15, bold=True,
             color=HUST_DARK, align=PP_ALIGN.RIGHT, anchor=MSO_ANCHOR.BOTTOM)


def build():
    prs = new_prs()

    # 1. Title
    s = add_slide(prs, "hust-red-169-title.png")
    add_text(s, 58, 225, 760, 150, "FIRMWARE ESP32 CHO DRONE KHẢO SÁT",
             size_px=46, bold=True, color=HUST_DARK, line_spacing=1.05)
    add_text(s, 58, 372, 720, 80,
             "Luồng cảm biến, bộ lọc, điều khiển và kết nối Server TCP/UDP",
             size_px=26, color=HUST_RED, line_spacing=1.1)
    add_text(s, 58, 470, 760, 70,
             ["UAV Survey NET · Báo cáo firmware ESP32 / FreeRTOS",
              "MPU6500 · PMW3901 · VL53L0X · Wi-Fi STA"],
             size_px=19, bold=True, color=INK, line_spacing=1.2, space_after=1)

    # 2. Overview
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "1. Tổng quan firmware & phân tách tác vụ", 2)
    add_text(s, 52, 92, 1176, 58, [
        [("Vòng khép kín: ", {}), ("Cảm biến → Ước lượng trạng thái → Điều khiển 4 động cơ → Kết nối Server", {"bold": True}),
         (". Task mạng chỉ ghi setpoint; chỉ task điều khiển được xuất PWM.", {})]
    ], size_px=21, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.12)

    add_text(s, 52, 164, 640, 22, "LUỒNG XỬ LÝ CHÍNH", size_px=14, bold=True,
             color=HUST_DARK, line_spacing=1)
    add_node(s, 52, 190, 640, 52, "Cảm biến",
             "MPU6500 (SPI) · PMW3901 (SPI) · VL53L0X (I2C) · ADC điện áp pin")
    add_arrow_down(s, 361, 244, 22, 20)
    add_node(s, 52, 266, 640, 72, "State Estimator",
             "Mahony 6-DOF + EKF độ cao + EKF vị trí 2D; dữ liệu chia sẻ qua uav_state_t (mutex)", soft=True)
    add_arrow_down(s, 361, 340, 22, 20)
    add_node(s, 52, 362, 640, 52, "Flight Control",
             "Cascade PID 4 tầng · mixer · LEDC PWM 20 kHz — nhịp 250 Hz")
    add_arrow_down(s, 361, 416, 22, 20)
    add_node(s, 52, 438, 640, 58, "4 động cơ",
             "Một chủ thể duy nhất ghi PWM; task khác chỉ thay đổi setpoint / đọc telemetry", dark=True)

    add_text(s, 726, 164, 502, 22, "TÁC VỤ & NHỊP CHẠY", size_px=14, bold=True,
             color=HUST_DARK, line_spacing=1)
    add_table(s, 726, 188, 502, [128, 106, 92, 176], [32, 40, 40, 42, 42, 42], [
        ["Tác vụ", "Core / Ưu tiên", "Nhịp", "Vai trò"],
        ["imu_task", "Core 1 / 6", "250 Hz", "MPU6500, lọc, Mahony, predict EKF"],
        ["flow_task", "Core 0 / 5", "20 Hz", "PMW3901 + VL53L0X, update EKF"],
        ["stabilizer_task", "Core 1 / 7", "250 Hz", "PID cascade → mixer → PWM"],
        ["uav_v1 (network)", "0–1 / 4", "sự kiện + 20 Hz", "Wi-Fi, TCP/UDP, auth, ACK, telemetry"],
        ["gyro_calib", "khi cần / 3", "1 lần", "Calib gyro chạy nền, ACK hoãn"],
    ], font_px=14.2, header_px=14.5)
    add_callout(s, 726, 450, 502, 70, [
        [("Chế độ server: ", {"bold": True, "color": HUST_DARK}),
         ("các task UDP debug/tuning cũ đã được loại khỏi build; chỉ còn đường mạng server, stabilizer và các task cảm biến.", {})]
    ], size_px=15.5)

    # 3. Sensor flow
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "2. Luồng dữ liệu cảm biến & phối hợp giữa các task", 3)
    col1_x, col2_x, col3_x = 52, 438, 828
    add_text(s, col1_x, 108, 350, 20, "CẢM BIẾN", size_px=14, bold=True, color=HUST_DARK, line_spacing=1)
    add_text(s, col2_x, 108, 350, 20, "TIỀN XỬ LÝ", size_px=14, bold=True, color=HUST_DARK, line_spacing=1)
    add_text(s, col3_x, 108, 380, 20, "ƯỚC LƯỢNG & CHIA SẺ", size_px=14, bold=True, color=HUST_DARK, line_spacing=1)
    rows = [
        ("MPU6500", "Accel + gyro · SPI · 250 Hz", "Bù bias & calib", "Gyro calib 250 mẫu; accel bias online",
         "Mahony 6-DOF", "Roll, pitch, yaw và az_world"),
        ("PMW3901", "Optical flow · SPI · 20 Hz", "LPF + notch", "Accel α = 0,30 · gyro α = 0,40 · notch 21 Hz",
         "EKF độ cao", "z, vz · predict 50 Hz / update 20 Hz"),
        ("VL53L0X", "ToF độ cao · I2C · 20 Hz", "Bù nghiêng / de-rotate", "Dùng roll, pitch, yaw hiện tại",
         "EKF vị trí 2D", "x, y, vx, vy · predict 50 Hz / update 20 Hz"),
        ("ADC GPIO36", "Điện áp pin 1S · đọc định kỳ", "Cổng điều kiện", "Chất lượng flow squal; thái độ / gyro ổn định",
         "uav_state_t", "Mutex → stabilizer 250 Hz; telemetry 20 Hz"),
    ]
    for i, (t1, s1, t2, s2, t3, s3) in enumerate(rows):
        y = 136 + i * 64
        add_node(s, col1_x, y, 342, 58, t1, s1, title_px=18, sub_px=14)
        add_node(s, col2_x, y, 350, 58, t2, s2, title_px=18, sub_px=14)
        add_node(s, col3_x, y, 400, 58, t3, s3, title_px=18, sub_px=14,
                 soft=(i == 3))
    for y in (136 + 0 * 64, 136 + 1 * 64, 136 + 2 * 64):
        add_arrow_right(s, 388, y + 12, 44, 34)
        add_arrow_right(s, 784, y + 12, 40, 34)
    add_callout(s, 52, 412, 1176, 58, [
        [("Phối hợp: ", {"bold": True, "color": HUST_DARK}),
         ("IMU 250 Hz chạy Mahony và dự đoán EKF (downsample 50 Hz); flow + ToF cập nhật 20 Hz; stabilizer lấy snapshot trạng thái và setpoint qua khóa; task mạng chỉ ghi setpoint qua critical section.", {})]
    ], size_px=16)
    add_callout(s, 52, 478, 1176, 58, [
        [("Hiệu năng: ", {"bold": True, "color": HUST_DARK}),
         ("task IMU và stabilizer giữ Core 1; flow_task ở Core 0; Wi-Fi stack ưu tiên Core 0, network task không ghim; Wi-Fi power-save tắt để giảm độ trễ.", {})]
    ], size_px=16)

    # 4. Filters
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "3. Các bộ lọc tiêu biểu", 4)
    card_w, card_h = 573, 102
    cards = [
        (52, 182, "Mahony 6-DOF", "ATTITUDE",
         "Hợp nhất gyro và accel: Kp = 2,0; Ki = 0,005. Cho roll/pitch ổn định, yaw tích phân gyro; xuất az_world cho tầng EKF."),
        (655, 182, "LPF & notch", "LỌC NHIỄU RUNG",
         "Accel LPF α = 0,30 (≈14 Hz); gyro LPF α = 0,40 (≈20 Hz); notch tĩnh 21 Hz cho gyro trục Z, Q = 6. Giảm nhiễu động cơ nhưng tăng trễ pha."),
        (52, 300, "EKF độ cao", "z, vz",
         "Predict 50 Hz; update bằng ToF 20 Hz đã bù nghiêng. Cố ý bỏ ngõ vào accel đứng vì dễ trôi theo bias; dùng cho altitude PID."),
        (655, 300, "EKF vị trí 2D", "x, y, vx, vy",
         "Predict 50 Hz từ accel ngang đã quay hệ trục; update optical flow 20 Hz đã de-rotate, lọc theo chất lượng squal và chỉ dùng accel khi thái độ ổn định."),
    ]
    for x, y, title, tag, body in cards:
        add_rect(s, x, y, card_w, card_h, fill=WHITE, line=LINE, radius=True)
        add_rect(s, x, y + 3, 5, card_h - 6, fill=HUST_RED)
        add_text(s, x + 16, y + 10, card_w - 30, 28, [
            [(title, {"bold": True, "color": HUST_DARK, "size_px": 19}),
             ("   " + tag, {"bold": True, "color": HUST_DARK, "size_px": 12})]
        ], size_px=19, line_spacing=1.0)
        add_text(s, x + 16, y + 40, card_w - 30, 56, body, size_px=16.5,
                 color=INK, line_spacing=1.1)
    add_callout(s, 52, 426, 1176, 58, [
        [("Calib gyro động: ", {"bold": True, "color": HUST_DARK}),
         ("lấy 250 mẫu @250 Hz (≈1 s), kiểm tra phương sai trước khi chấp nhận bias; nếu drone rung/chuyển động sẽ từ chối. Trạng thái ước lượng được reset khi calib hoặc khi kết nối server lại (chỉ lúc DISARM).", {})]
    ], size_px=16)

    # 5. Control
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "4. Điều khiển & phối hợp nhận lệnh/setpoint", 5)
    add_text(s, 52, 160, 500, 20, "ĐƯỜNG SETPOINT", size_px=14, bold=True,
             color=HUST_DARK, line_spacing=1)
    add_node(s, 52, 184, 520, 58, "TCP command", "ARM · TAKEOFF · LAND · HOLD · CALIB", soft=True)
    add_arrow_down(s, 301, 244, 22, 20)
    add_node(s, 52, 266, 520, 58, "hardware_network", "Kiểm tra trạng thái · khóa portMUX")
    add_arrow_down(s, 301, 326, 22, 20)
    add_node(s, 52, 348, 520, 58, "drone_setpoint_t", "z · vx/vy · yaw_rate · armed · x/y target")
    add_arrow_down(s, 301, 408, 22, 20)
    add_text(s, 326, 410, 200, 20, "snapshot 250 Hz", size_px=13.5, color=GRAY, anchor=MSO_ANCHOR.MIDDLE)
    add_node(s, 52, 430, 520, 58, "flight_control_step()", "Cascade PID → mixer → 4 PWM", dark=True)

    add_text(s, 610, 160, 600, 20, "CASCADE ĐIỀU KHIỂN", size_px=14, bold=True,
             color=HUST_DARK, line_spacing=1)
    add_chain(s, 610, 184, ["Vị trí x,y", "Vận tốc", "Góc roll/pitch", "Rate gyro", "Mixer"])
    add_chain(s, 610, 228, ["Độ cao z", "Vận tốc vz", "Thrust"])
    add_text(s, 610, 274, 618, 130, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Bù điện áp pin 1S theo điện áp tải; clamp PWM, slew rate và boost chống kẹt gần mặt đất.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("HOLD", {"bold": True}), (" giữ vị trí x/y hiện tại; ", {}), ("LAND", {"bold": True}),
         (" khóa x/y, giảm z về 5 cm trong ~3 s rồi disarm.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Chỉ ", {}), ("stabilizer task", {"bold": True}),
         (" ghi PWM; task mạng không gọi motor/PID.", {})],
    ], size_px=17.5, line_spacing=1.15, space_after=3)
    add_callout(s, 610, 424, 618, 64, [
        [("Ràng buộc: ", {"bold": True, "color": HUST_DARK}),
         ("CALIB chỉ khi DISARM; TAKEOFF chỉ khi đã ARM; RTL/GOTO/waypoint chưa hiện thực trên phần cứng → trả lỗi không hỗ trợ.", {})]
    ], size_px=15.5)

    # 6. TCP/UDP
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "5. Kết nối Server: TCP cho điều khiển, UDP cho telemetry", 6)
    add_node(s, 52, 190, 286, 58, "ESP32", "Wi-Fi STA · DHCP · tắt power-save", soft=True)
    add_rect(s, 360, 164, 504, 58, fill=SOFT_RED, line=PINK_LINE, radius=True)
    add_rect(s, 360, 164, 5, 58, fill=HUST_RED)
    add_text(s, 376, 169, 478, 50, [
        [("TCP :8080 — xác thực · lệnh · ACK · PING/PONG", {"bold": True, "color": RGBColor(0x7F, 0x1D, 0x1D), "size_px": 16})],
    ], size_px=16, line_spacing=1.0)
    add_text(s, 376, 190, 478, 30,
             "AUTH: nonce 16 B → SHA-256(nonce ‖ key) → token; khung 12 B: 0xBEEF · ver 1 · type · seq · len",
             size_px=13.2, color=MUTED, line_spacing=1.0)
    add_rect(s, 360, 228, 504, 58, fill=BLUE_BG, line=RGBColor(0xDB, 0xEA, 0xFE), radius=True)
    add_rect(s, 360, 228, 5, 58, fill=RGBColor(0x1D, 0x4E, 0xD8))
    add_text(s, 376, 233, 478, 48, [
        [("UDP :8081 — telemetry 20 Hz", {"bold": True, "color": RGBColor(0x1E, 0x3A, 0x8A), "size_px": 16})],
        [("80 byte/gói: header 12 + session token 16 + payload 52", {"color": MUTED, "size_px": 13.2})]
    ], size_px=13.2, line_spacing=1.02)
    add_node(s, 900, 190, 328, 58, "Server C", ":8080 TCP · :8081 UDP · epoll", soft=True)
    add_table(s, 52, 306, 1176, [150, 440, 586], [31, 39, 39, 39, 39], [
        ["Tiêu chí", "TCP — :8080", "UDP — :8081"],
        ["Vai trò", "Xác thực, gửi lệnh, ACK, heartbeat", "Telemetry trạng thái bay 20 Hz"],
        ["Nội dung", "AUTH_REQ/RES, ARM/TAKEOFF/LAND/HOLD/CALIB, CMD_ACK, PING/PONG", "Timestamp, độ cao, thái độ, tốc độ, pin, mode, flags, RSSI, x/y local"],
        ["Cơ chế", "Stream có thứ tự; ghép khung; ACK theo sequence; timeout 6 s", "Best-effort; seq tăng dần; server đếm mất mẫu lost"],
        ["Khi lỗi", "Mất PONG 4,5 s → server gửi LAND; mất kết nối → reconnect", "Mất gói chỉ tăng lost; không đóng phiên TCP"],
    ], font_px=15, header_px=15, bold_first_col=True)
    add_callout(s, 52, 520, 1176, 58, [
        [("Vì sao tách? ", {"bold": True, "color": HUST_DARK}),
         ("TCP bảo đảm thứ tự/ACK cho lệnh điều khiển và xác thực; UDP nhẹ, độ trễ thấp cho telemetry 20 Hz và chấp nhận mất mẫu. Khóa phiên UDP được kiểm tra bằng ", {}),
         ("session token", {"bold": True}), (" + IP nguồn.", {})]
    ], size_px=16)

    # 7. Telemetry & failsafe
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "6. Gói telemetry & failsafe khi liên kết yếu", 7)
    add_text(s, 52, 112, 620, 20, "UDP TELEMETRY — 80 BYTE", size_px=14, bold=True,
             color=HUST_DARK, line_spacing=1)
    add_rect(s, 52, 134, 620, 46, fill=SOFT_RED)
    add_rect(s, 52 + 120, 134, 160, 46, fill=RGBColor(0xFF, 0xF7, 0xED))
    add_rect(s, 52 + 280, 134, 340, 46, fill=BLUE_BG)
    add_text(s, 52, 134, 120, 46, "Header 12 B", size_px=14, bold=True, color=HUST_DARK,
             align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)
    add_text(s, 172, 134, 160, 46, "Token 16 B", size_px=14, bold=True,
             color=RGBColor(0x9A, 0x34, 0x12), align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)
    add_text(s, 332, 134, 340, 46, "Telemetry 52 B", size_px=14, bold=True,
             color=RGBColor(0x1E, 0x3A, 0x8A), align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)
    add_table(s, 52, 192, 620, [110, 510], [30, 30, 30, 30, 30, 30, 30], [
        ["Byte", "Nội dung"],
        ["0–7", "timestamp_ms (u64)"],
        ["16–19", "alt_cm (i32) — độ cao ToF/EKF"],
        ["20–27", "roll, pitch, yaw, heading (0,01°) — heading hiện để 0"],
        ["28–31", "ground speed (cm/s) + battery (mV)"],
        ["32–35", "mode, flags, satellites, RSSI"],
        ["46–49", "x_cm, y_cm local (i16); flags bit4 bật"],
    ], font_px=14.5, header_px=14.5)
    add_callout(s, 52, 408, 620, 68, [
        [("Không có GPS: ", {"bold": True, "color": HUST_DARK}),
         ("lat/lon, heading, satellites để 0; trường môi trường hiện để 0. Telemetry pin/RSSI/vị trí local được bổ sung gần đây.", {})]
    ], size_px=15.5)

    add_text(s, 710, 112, 518, 20, "FAILSAFE — HẠ CÁNH TẠI CHỖ", size_px=14, bold=True,
             color=HUST_DARK, line_spacing=1)
    add_node(s, 710, 134, 518, 58, "Server — mất USER", "Không còn USER 5 s → gửi CMD_LAND qua TCP", soft=True, title_px=18, sub_px=14)
    add_node(s, 710, 196, 518, 58, "Server — mất PONG", "Không PONG 4,5 s (≈2 PING liên tiếp) → gửi CMD_LAND qua TCP", soft=True, title_px=18, sub_px=14)
    add_node(s, 710, 258, 518, 58, "ESP32 — mất liên kết", "Mất TCP/Wi-Fi hoặc PING > 4,5 s → tự LAND cục bộ", soft=True, title_px=18, sub_px=14)
    add_node(s, 710, 320, 518, 58, "Trình tự LAND", "Khóa x/y hiện tại · giảm z 3 s → 5 cm · chờ 0,5 s · disarm", title_px=18, sub_px=14)
    add_callout(s, 710, 396, 518, 80, [
        [("An toàn: ", {"bold": True, "color": HUST_DARK}),
         ("chỉ tác động khi armed; không cắt động cơ ngay; tiếp tục hạ cánh dù kết nối có hồi lại.", {})]
    ], size_px=15.5)

    # 8. Difficulties 1
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "7. Khó khăn thiết kế (1): real-time & cảm biến", 8)
    diff1 = [
        [("Real-time trên 2 nhân 160 MHz.", {"bold": True, "color": HUST_DARK}),
         (" Vừa chạy IMU 250 Hz + điều khiển 250 Hz, vừa gánh Wi-Fi stack và mạng; phải ghim task: IMU/stabilizer Core 1, flow/mạng Core 0, ưu tiên 5/6/7 và kiểm soát jitter vòng 4 ms.", {})],
        [("Chia sẻ trạng thái giữa nhiều task.", {"bold": True, "color": HUST_DARK}),
         (" uav_state_t bảo vệ bằng mutex, setpoint bằng critical section; task mạng không được gọi motor/PID. Khóa lâu hoặc sai thứ tự dễ gây trễ/treo vòng điều khiển.", {})],
        [("Nhiễu rung động cơ và trôi bias.", {"bold": True, "color": HUST_DARK}),
         (" Gyro/accel bị nhiễu theo RPM; phải kết hợp LPF và notch 21 Hz, nhưng lọc càng mạnh càng tăng trễ pha. Calib gyro cần drone đứng yên; kiểm tra phương sai để từ chối mẫu rung.", {})],
        [("Optical flow & ToF không phải lúc nào cũng tin cậy.", {"bold": True, "color": HUST_DARK}),
         (" Phụ thuộc bề mặt, ánh sáng, độ cao; cần cổng chất lượng squal và cổng thái độ/gyro trước khi dùng accel; Q/R của EKF phải tinh chỉnh theo thực nghiệm.", {})],
    ]
    y = 128
    for i, item in enumerate(diff1, 1):
        add_num_item(s, 52, y, 1176, i, item, h=82, size_px=17.5)
        y += 88
    add_callout(s, 52, 492, 1176, 58, [
        [("Calib gyro mất ≈1 s: ", {"bold": True, "color": HUST_DARK}),
         ("phải chạy worker riêng để không chặn TCP heartbeat/telemetry; ACK chỉ gửi khi calib hoàn tất.", {})]
    ], size_px=16)

    # 9. Difficulties 2
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "8. Khó khăn thiết kế (2): Wi-Fi, an toàn & tài nguyên", 9)
    diff2 = [
        [("Wi-Fi là nút cổ chai.", {"bold": True, "color": HUST_DARK}),
         (" Half-duplex, jitter và mất gói; từng chạy các task UDP debug/tuning 250 Hz broadcast làm mất tới ~50% telemetry. Đã loại chúng khỏi chế độ server; UDP telemetry lỗi không được làm đứt phiên TCP.", {})],
        [("Kết nối phải tự phục hồi.", {"bold": True, "color": HUST_DARK}),
         (" TCP là stream nên phải ghép khung 12 byte; xử lý timeout PING/PONG, Wi-Fi đổi IP, mất mạng; socket non-blocking; backoff 1→2→4→8 s và gửi lại auth.", {})],
        [("An toàn & failsafe.", {"bold": True, "color": HUST_DARK}),
         (" Mất liên kết không được cắt motor ngay; LAND tại chỗ; ngưỡng 4,5 s/5 s/6 s; CALIB chỉ khi DISARM; tránh vòng lặp reset khi reconnect — chỉ reset trạng thái ước lượng khi đang disarm; LED báo kết nối/calib.", {})],
        [("Tài nguyên hạn chế.", {"bold": True, "color": HUST_DARK}),
         (" RAM/flash nhỏ, stack task 4–6 KB, mbedTLS SHA-256, bus SPI/I2C/ADC dùng chung; giao thức fixed-point big-endian 52 B, không cấp phát động trong đường nóng và phải kiểm thử thực tế với cánh quạt tháo rời.", {})],
    ]
    y = 128
    for i, item in enumerate(diff2, 1):
        add_num_item(s, 52, y, 1176, i, item, h=82, size_px=17.5)
        y += 88
    add_callout(s, 52, 492, 1176, 58, [
        [("Thực tế: ", {"bold": True, "color": HUST_DARK}),
         ("chưa có digital twin đầy đủ cho board; PID, bộ lọc và ngưỡng failsafe cần tinh chỉnh dần qua log telemetry và thử nghiệm an toàn.", {})]
    ], size_px=16)

    # 10. Conclusion
    s = add_slide(prs, "hust-red-169-content-full.png")
    add_header(s, "9. Kết luận", 10)
    add_text(s, 52, 130, 1176, 46, [
        [("Firmware ESP32 được tổ chức thành 4 lớp rõ ràng: ", {}),
         ("cảm biến → ước lượng → điều khiển → mạng & an toàn", {"bold": True}), (".", {})]
    ], size_px=21, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.1)
    add_text(s, 76, 200, 1120, 260, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Ước lượng: ", {"bold": True}),
         ("Mahony 6-DOF + LPF/notch + 2 EKF (độ cao và vị trí 2D), chia sẻ trạng thái an toàn giữa các task.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Điều khiển: ", {"bold": True}),
         ("cascade PID 4 tầng ở 250 Hz, chỉ một task sở hữu PWM; HOLD/LAND dùng setpoint và khóa an toàn.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Mạng: ", {"bold": True}),
         ("TCP cho xác thực/lệnh/ACK/heartbeat; UDP cho telemetry 20 Hz nhẹ, chịu mất mẫu; token phiên và sequence bảo vệ dữ liệu.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Đã có: ", {"bold": True}),
         ("telemetry 20 Hz ổn định, pin/RSSI/vị trí local X/Y, calib gyro qua TCP, failsafe hạ cánh tại chỗ, LED trạng thái.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Giới hạn & hướng tiếp theo: ", {"bold": True}),
         ("chưa có GPS/RTL/waypoint trên phần cứng; landing đang open-loop ~3 s; cần kiểm chứng thêm trên board thật, hướng tới fusion GPS/baro, logging/OTA và tinh chỉnh tự động.", {})],
    ], size_px=20, line_spacing=1.14, space_after=7)
    add_callout(s, 52, 502, 1176, 58, [
        [("Điểm cốt lõi: ", {"bold": True, "color": HUST_DARK}),
         ("tách lớp giúp firmware vừa đủ nhanh cho vòng điều khiển, vừa đủ tin cậy và an toàn khi làm việc qua Wi-Fi.", {})]
    ], size_px=16)

    # 11. End
    add_slide(prs, "hust-red-169-end.png")

    prs.save(OUTPUT)
    print(f"OK: {OUTPUT}")


if __name__ == "__main__":
    build()
