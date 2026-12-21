#!/usr/bin/env python3
"""Build the combined UAV Survey Net group presentation on the HUST template."""

from __future__ import annotations

import copy
import sys
from pathlib import Path

from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_SHAPE, MSO_SHAPE_TYPE
from pptx.enum.text import MSO_ANCHOR, MSO_AUTO_SIZE, PP_ALIGN
from pptx.oxml.ns import qn

ROOT = Path(__file__).resolve().parent
FW_DIR = ROOT / "esp32_firmware"
FW_PPTX = FW_DIR / "slides.pptx"
OUTPUT = ROOT / "UAV_Survey_Net_group_slides.pptx"

sys.path.insert(0, str(FW_DIR))
import build_pptx as fw  # noqa: E402  (local helper module)

WHITE = fw.WHITE
INK = fw.INK
MUTED = fw.MUTED
GRAY = fw.GRAY
LINE = fw.LINE
HUST_RED = fw.HUST_RED
HUST_DARK = fw.HUST_DARK
PINK_BG = fw.PINK_BG
SOFT_RED = fw.SOFT_RED
PINK_LINE = fw.PINK_LINE
BLUE_BG = fw.BLUE_BG
FONT = fw.FONT


def _strip_style(shape):
    style = shape._element.find(qn("p:style"))
    if style is not None:
        shape._element.remove(style)


def add_content(prs, title, number):
    slide = fw.add_slide(prs, "hust-red-169-content-full.png")
    fw.add_header(slide, title, number)
    return slide


def add_simple_box(slide, x, y, w, h, text, *, fill=SOFT_RED, line=PINK_LINE,
                   size_px=18, bold=True, color=INK, radius=True):
    shape = fw.add_rect(slide, x, y, w, h, fill=fill, line=line, radius=radius)
    tf = shape.text_frame
    tf.word_wrap = True
    tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    tf.margin_left = fw.X(8)
    tf.margin_right = fw.X(8)
    tf.margin_top = fw.X(2)
    tf.margin_bottom = fw.X(2)
    p = tf.paragraphs[0]
    p.alignment = PP_ALIGN.CENTER
    p.line_spacing = 1.02
    r = p.add_run()
    r.text = text
    r.font.name = FONT
    r.font.size = fw.F(size_px)
    r.font.bold = bold
    r.font.color.rgb = color
    return shape


def add_card(slide, x, y, w, h, title, paras, *, title_px=20, body_px=16):
    fw.add_rect(slide, x, y, w, h, fill=WHITE, line=LINE, radius=True)
    fw.add_rect(slide, x, y + 3, 5, h - 6, fill=HUST_RED)
    fw.add_text(slide, x + 16, y + 9, w - 28, 30, title, size_px=title_px,
                bold=True, color=HUST_DARK, line_spacing=1.0)
    fw.add_text(slide, x + 16, y + 42, w - 28, h - 50, paras, size_px=body_px,
                color=INK, line_spacing=1.12, space_after=2)


def add_arrow_shape(slide, x, y, w, h, *, direction="right", both=False,
                    color=INK):
    if both:
        kind = MSO_SHAPE.LEFT_RIGHT_ARROW
    elif direction == "left":
        kind = MSO_SHAPE.LEFT_ARROW
    elif direction == "down":
        kind = MSO_SHAPE.DOWN_ARROW
    elif direction == "updown":
        kind = MSO_SHAPE.UP_DOWN_ARROW
    else:
        kind = MSO_SHAPE.RIGHT_ARROW
    shape = slide.shapes.add_shape(kind, fw.X(x), fw.X(y), fw.X(w), fw.X(h))
    shape.fill.solid()
    shape.fill.fore_color.rgb = color
    shape.line.fill.background()
    shape.shadow.inherit = False
    _strip_style(shape)
    return shape


def add_lifeline(slide, x, y1, y2):
    fw.add_rect(slide, x - 1, y1, 2, y2 - y1, fill=RGBColor(0x9C, 0xA3, 0xAF))


def add_seq_message(slide, x1, x2, y, label):
    left, right = min(x1, x2), max(x1, x2)
    add_arrow_shape(slide, left, y, right - left, 7,
                    direction="right" if x2 > x1 else "left")
    fw.add_text(slide, left, y - 27, right - left, 22, label, size_px=14.5,
                bold=True, color=INK, align=PP_ALIGN.CENTER,
                anchor=MSO_ANCHOR.BOTTOM, line_spacing=1.0)


def add_title_slide(prs):
    s = fw.add_slide(prs, "hust-red-169-title.png")
    fw.add_text(s, 58, 220, 780, 135, "HỆ THỐNG UAV SURVEY NET",
                size_px=46, bold=True, color=HUST_DARK, line_spacing=1.05)
    fw.add_text(s, 58, 365, 760, 78,
                "Điều khiển UAV · IT4062 / Thực hành Lập trình mạng",
                size_px=26, color=HUST_RED, line_spacing=1.1)
    fw.add_text(s, 58, 462, 780, 90, [
        "Nhóm [số nhóm] · Lớp [mã lớp]",
        "[Điền tên thành viên]",
        "ESP32 · Server C · Web Client",
    ], size_px=19, bold=True, color=INK, line_spacing=1.2, space_after=1)


def add_agenda(prs):
    s = add_content(prs, "Nội dung trình bày", 2)
    fw.add_text(s, 52, 96, 1176, 38,
                "Từ kiến trúc hệ thống, giao thức và server đến firmware ESP32 và client C99.",
                size_px=20, color=RGBColor(0x37, 0x41, 0x51))
    items = [
        ("01", "Tổng quan hệ thống", "Kiến trúc 3 lớp, 2 nhánh thật/mô phỏng, điều khiển có đích."),
        ("02", "Giao thức & Server", "Khung v1, xác thực, lệnh & ACK, epoll/CSV, bridge, failsafe."),
        ("03", "Firmware ESP32", "Cảm biến, bộ lọc, điều khiển, kết nối TCP/UDP."),
        ("04", "Client C99", "Kiến trúc, framing, auth, 2 nhánh, vòng chọn 50 ms, web UI."),
        ("05", "Kiểm thử & Demo", "Kiểm thử toàn hệ thống và kịch bản demo SIM."),
        ("06", "Kết luận", "Kết quả đạt được, giới hạn và hướng phát triển."),
    ]
    positions = [(52, 158), (655, 158), (52, 300), (655, 300), (52, 442), (655, 442)]
    for i, ((num, title, desc), (x, y)) in enumerate(zip(items, positions)):
        fw.add_rect(s, x, y, 573, 122, fill=WHITE, line=LINE, radius=True)
        fw.add_rect(s, x, y + 3, 5, 116, fill=HUST_RED)
        fw.add_text(s, x + 20, y + 22, 70, 56, num, size_px=34, bold=True,
                    color=HUST_RED, line_spacing=1.0)
        fw.add_text(s, x + 98, y + 18, 450, 32, title, size_px=21, bold=True,
                    color=HUST_DARK, line_spacing=1.0)
        fw.add_text(s, x + 98, y + 58, 450, 54, desc, size_px=16.5,
                    color=INK, line_spacing=1.12)


def add_overview(prs):
    s = add_content(prs, "I. Tổng quan hệ thống — Giám sát & điều khiển UAV", 3)
    fw.add_text(s, 52, 100, 1176, 58, [
        [("Hệ thống 3 lớp UAV – Server – Client; ", {}),
         ("mỗi thời điểm server phục vụ 1 UAV cho mỗi nhánh thật/mô phỏng.", {"bold": True})]
    ], size_px=20, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.12)
    cards = [
        ("2 nhánh song song", [
            "ESP32 thật: cảm biến + PID 250 Hz.",
            "Bridge PX4 SIH: MAVLink + mô phỏng.",
            "Cùng giao thức UAV v1, khác bộ điều khiển và nguồn trạng thái.",
        ]),
        ("Điều khiển có đích", [
            "Mỗi lệnh chọn REAL (targets=1) hoặc SIM (targets=2).",
            "Mặc định mô phỏng; không gửi đồng thời.",
            "ACK trả đúng nhánh nhận lệnh.",
        ]),
        ("Dữ liệu theo nguồn", [
            "Mỗi nhánh có telemetry, ring 4096 mẫu, CSV và controller TCP riêng.",
            "Web C nhận radar/HUD/waypoint qua Client C.",
        ]),
    ]
    for i, (title, paras) in enumerate(cards):
        add_card(s, 52 + i * 392, 176, 368, 250, title,
                 [[("• ", {"color": HUST_RED, "bold": True}), (p, {})] for p in paras],
                 title_px=20, body_px=16)
    fw.add_callout(s, 52, 480, 1176, 64, [
        [("Server không tự bay: ", {"bold": True, "color": HUST_DARK}),
         ("chỉ xác thực, định tuyến lệnh, chờ ACK, phân phối telemetry và ghi log. Giao diện web mặc định gửi mô phỏng.", {})]
    ], size_px=16.5)


def add_architecture(prs):
    s = add_content(prs, "I. Kiến trúc toàn hệ thống", 4)
    fw.add_node(s, 52, 150, 270, 86, "ESP32 thật",
                "Cảm biến · EKF · PID 250 Hz")
    fw.add_node(s, 52, 320, 270, 86, "Bridge + PX4 SIH",
                "giao thức v1 ↔ MAVLink", soft=True)
    fw.add_node(s, 475, 208, 320, 112, "Server trung tâm",
                "epoll · 2 nhánh · TCP 8080 / UDP 8081", soft=True)
    fw.add_node(s, 915, 150, 300, 86, "Client C / Web",
                "TCP v1 ↔ HTTP/SSE · Radar/HUD")
    fw.add_node(s, 915, 320, 300, 86, "Trình duyệt",
                "Radar · HUD · lệnh · waypoint")
    add_arrow_shape(s, 323, 188, 151, 10, both=True)
    fw.add_text(s, 325, 156, 147, 20, "TCP / UDP", size_px=13.5, bold=True,
                color=HUST_DARK, align=PP_ALIGN.CENTER)
    add_arrow_shape(s, 323, 358, 151, 10, both=True)
    fw.add_text(s, 325, 326, 147, 20, "TCP / UDP", size_px=13.5, bold=True,
                color=HUST_DARK, align=PP_ALIGN.CENTER)
    add_arrow_shape(s, 796, 188, 118, 10, both=True)
    fw.add_text(s, 798, 156, 114, 20, "TCP v1", size_px=13.5, bold=True,
                color=HUST_DARK, align=PP_ALIGN.CENTER)
    add_arrow_shape(s, 1058, 240, 16, 78, direction="updown")
    fw.add_text(s, 1084, 262, 120, 24, "HTTP / SSE", size_px=13.5, bold=True,
                color=HUST_DARK, anchor=MSO_ANCHOR.MIDDLE)
    fw.add_callout(s, 52, 468, 1176, 84, [
        [("Hai nhánh dùng cùng giao thức UAV v1 nhưng khác bộ điều khiển và nguồn trạng thái. ", {}),
         ("Client C", {"bold": True}), (" nhận telemetry từ Server qua TCP v1 và đẩy Radar/HUD tới trình duyệt bằng HTTP/SSE; ", {}),
         ("Hawkeye", {"bold": True}), (" xem PX4 SIH trực tiếp qua MAVLink.", {})]
    ], size_px=16.5)


def add_protocol_frame(prs):
    s = add_content(prs, "II. Giao thức tầng ứng dụng — Khung dữ liệu UAV phiên bản 1", 5)
    fw.add_text(s, 52, 108, 600, 22, "Header cố định 12 byte", size_px=15,
                bold=True, color=HUST_DARK, line_spacing=1)
    fw.add_text(s, 892, 108, 330, 22, "Payload 0–65535 byte", size_px=15,
                bold=True, color=HUST_DARK, line_spacing=1)
    segs = [
        (52, 150, "magic", "2 byte"),
        (212, 190, "version, type", "1 + 1 byte"),
        (412, 240, "seq", "4 byte"),
        (662, 220, "length", "4 byte"),
        (892, 336, "payload", "0–65535 byte"),
    ]
    for x, w, title, sub in segs:
        fill = BLUE_BG if title == "payload" else SOFT_RED
        line = RGBColor(0xDB, 0xEA, 0xFE) if title == "payload" else PINK_LINE
        col = RGBColor(0x1E, 0x3A, 0x8A) if title == "payload" else INK
        shape = fw.add_rect(s, x, 136, w, 72, fill=fill, line=line, radius=True)
        tf = shape.text_frame
        tf.word_wrap = True
        tf.margin_left = tf.margin_right = fw.X(5)
        tf.margin_top = tf.margin_bottom = fw.X(2)
        tf.vertical_anchor = MSO_ANCHOR.MIDDLE
        p = tf.paragraphs[0]
        p.alignment = PP_ALIGN.CENTER
        p.line_spacing = 1.0
        r = p.add_run()
        r.text = title
        r.font.name = FONT
        r.font.size = fw.F(17)
        r.font.bold = True
        r.font.color.rgb = col
        p2 = tf.add_paragraph()
        p2.alignment = PP_ALIGN.CENTER
        p2.line_spacing = 1.0
        r2 = p2.add_run()
        r2.text = sub
        r2.font.name = FONT
        r2.font.size = fw.F(14)
        r2.font.color.rgb = MUTED
    fw.add_text(s, 52, 242, 620, 22, "UDP telemetry — 80 byte", size_px=15,
                bold=True, color=HUST_DARK, line_spacing=1)
    fw.add_rect(s, 52, 266, 176, 44, fill=SOFT_RED)
    fw.add_rect(s, 228, 266, 235, 44, fill=RGBColor(0xFF, 0xF7, 0xED))
    fw.add_rect(s, 463, 266, 765, 44, fill=BLUE_BG)
    fw.add_text(s, 52, 266, 176, 44, "Header 12 B", size_px=14, bold=True,
                color=HUST_DARK, align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)
    fw.add_text(s, 228, 266, 235, 44, "Token 16 B", size_px=14, bold=True,
                color=RGBColor(0x9A, 0x34, 0x12), align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)
    fw.add_text(s, 463, 266, 765, 44, "Telemetry 52 B", size_px=14, bold=True,
                color=RGBColor(0x1E, 0x3A, 0x8A), align=PP_ALIGN.CENTER, anchor=MSO_ANCHOR.MIDDLE)
    fw.add_text(s, 52, 336, 570, 160, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Big-endian; TCP là stream nên có thể phân mảnh/gộp khung → buffer ghép khung.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("UDP telemetry: header 12 + token 16 + mẫu 52 = 80 byte; token gắn phiên.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("AUTH: nonce 16 byte; digest SHA-256(nonce ‖ khóa 32 B); token phiên 16 byte.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("PING/PONG giữ phiên; timeout/offline theo deadline.", {})],
    ], size_px=15.5, line_spacing=1.12, space_after=3)
    fw.add_text(s, 650, 336, 578, 160, [
        [("NHÓM OPCODE", {"bold": True, "color": HUST_DARK, "size_px": 14})],
        [("• ", {"color": HUST_RED, "bold": True}), ("0x01–0x03: AUTH_CHALLENGE / AUTH_REQ / AUTH_RES", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("0x10–0x18: TAKEOFF, LAND, RTL, GOTO, ARM, WAYPOINT, SET_MODE, ACK, CALIB", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("0x20–0x23: TELEMETRY / PUSH / SUBSCRIBE / UNSUBSCRIBE", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("0x30–0x31: PING/PONG · 0x40–0x43: STATUS/HISTORY · 0x50/0x7F: EVENT/ERROR", {})],
    ], size_px=14.5, line_spacing=1.12, space_after=2)
    fw.add_callout(s, 52, 520, 1176, 64, [
        [("TCP", {"bold": True, "color": HUST_DARK}), (" mang lệnh/ACK cần tin cậy; ", {}),
         ("UDP", {"bold": True, "color": RGBColor(0x1E, 0x3A, 0x8A)}),
         (" mang telemetry 20 Hz chịu mất mẫu; server kiểm tra token + IP nguồn cho UDP.", {})]
    ], size_px=16.5)


def add_auth_session(prs):
    s = add_content(prs, "II. Xác thực, phiên mạng & trạng thái bay", 6)
    fw.add_text(s, 52, 112, 560, 22, "XÁC THỰC ỨNG DỤNG", size_px=14,
                bold=True, color=HUST_DARK, line_spacing=1)
    fw.add_node(s, 52, 140, 560, 64, "1. Challenge",
                "Server tạo nonce 16 byte riêng cho mỗi kết nối.")
    fw.add_arrow_down(s, 321, 208, 22, 18)
    fw.add_node(s, 52, 232, 560, 64, "2. Kiểm tra",
                "Client gửi role, ID, SHA-256(nonce ‖ khóa 32 B).")
    fw.add_arrow_down(s, 321, 300, 22, 18)
    fw.add_node(s, 52, 324, 560, 64, "3. Cấp phiên",
                "AUTH_RES OK → token 16 byte; token dùng cho UDP telemetry.")
    fw.add_callout(s, 52, 404, 560, 66, [
        [("Account lưu SHA-256(salt ‖ password); khóa 32 B được provision; digest không truyền mật khẩu.", {})]
    ], size_px=15)

    fw.add_text(s, 660, 112, 270, 22, "PHIÊN MẠNG", size_px=14, bold=True,
                color=HUST_DARK, line_spacing=1)
    fw.add_text(s, 958, 112, 270, 22, "TRẠNG THÁI BAY", size_px=14, bold=True,
                color=HUST_DARK, line_spacing=1)
    chain_a = ["TCP kết nối", "CHALLENGE / AUTH", "Phiên USER hoặc UAV", "Timeout / ngắt kết nối"]
    chain_b = ["DISARMED", "ARM / TAKEOFF", "Bay / giữ vị trí", "LAND / LANDED"]
    for i in range(4):
        y = 140 + i * 64
        add_simple_box(s, 660, y, 270, 48, chain_a[i], size_px=16.5)
        add_simple_box(s, 958, y, 270, 48, chain_b[i], size_px=16.5,
                       fill=WHITE, line=LINE)
        if i < 3:
            fw.add_arrow_down(s, 784, y + 48, 22, 16)
            fw.add_arrow_down(s, 1082, y + 48, 22, 16)
    fw.add_callout(s, 52, 486, 1176, 78, [
        [("Mỗi nhánh chỉ nhận 1 UAV (role 1); ", {}),
         ("ARM trước TAKEOFF", {"bold": True}), (" (mặc định 50 cm); ", {}),
         ("LAND hạ tại chỗ", {"bold": True}), ("; PX4 RTL về home; ESP32 hỗ trợ ARM, TAKEOFF, LAND, HOLD, CALIB. Heartbeat PING/PONG timeout 6 s.", {})]
    ], size_px=16)


def add_command_ack(prs):
    s = add_content(prs, "II. Lệnh & ACK qua server", 7)
    for x, w, text in [(52, 240, "USER / Web C"), (520, 240, "Server"), (988, 240, "UAV")]:
        add_simple_box(s, x, 125, w, 50, text, size_px=18)
    for x in (172, 640, 1108):
        add_lifeline(s, x, 175, 520)
    add_seq_message(s, 172, 640, 235, "ROUTED_COMMAND · user_seq=9 · target REAL/SIM")
    add_seq_message(s, 640, 1108, 315, "Lệnh v1 · wire_seq=101")
    add_seq_message(s, 1108, 640, 395, "CMD_ACK · wire_seq=101")
    add_seq_message(s, 640, 172, 475, "ACK theo nguồn · user_seq=9")
    fw.add_callout(s, 52, 535, 1176, 72, [
        [("Server giữ owner, branch, user_seq ↔ wire_seq; ACK trả đúng người gửi và đúng nhánh; mỗi lệnh chọn REAL hoặc SIM. ", {}),
         ("Pending quá command_ms (mặc định 5 s) → ACK ERR_BUSY; UAV offline → ERR_UAV_OFFLINE; UAV chỉ gửi ACK/PONG.", {})]
    ], size_px=15.5)


def add_server(prs):
    s = add_content(prs, "III. Server: mạng epoll & ghi CSV song song", 8)
    add_simple_box(s, 52, 135, 660, 48, "Một luồng mạng dùng epoll", size_px=17)
    fw.add_arrow_down(s, 371, 184, 22, 20)
    add_simple_box(s, 52, 208, 660, 48, "TCP listener, client và UDP", size_px=17,
                   fill=WHITE, line=LINE)
    fw.add_arrow_down(s, 371, 258, 22, 20)
    add_simple_box(s, 160, 282, 444, 48, "epoll_wait + timers", size_px=17)
    fw.add_text(s, 190, 332, 40, 22, "↙", size_px=20, bold=True, color=HUST_RED)
    fw.add_text(s, 540, 332, 40, 22, "↘", size_px=20, bold=True, color=HUST_RED)
    add_simple_box(s, 52, 356, 310, 48, "Đọc / gửi khung", size_px=17,
                   fill=WHITE, line=LINE)
    add_simple_box(s, 380, 356, 310, 48, "Telemetry, ring", size_px=17,
                   fill=WHITE, line=LINE)
    fw.add_arrow_down(s, 196, 406, 22, 20)
    fw.add_arrow_down(s, 524, 406, 22, 20)
    add_simple_box(s, 52, 430, 310, 48, "Worker CSV thật", size_px=17)
    add_simple_box(s, 380, 430, 310, 48, "Worker CSV SIM", size_px=17)

    fw.add_text(s, 760, 132, 468, 340, [
        [("Theo dõi socket", {"bold": True, "color": HUST_DARK, "size_px": 18})],
        [("Epoll xử lý nhiều kết nối trên một luồng mạng.", {"size_px": 15.5})],
        [("I/O không chặn", {"bold": True, "color": HUST_DARK, "size_px": 18})],
        [("Buffer giữ phần nhận thiếu và phần chưa gửi hết.", {"size_px": 15.5})],
        [("Ghi đĩa độc lập", {"bold": True, "color": HUST_DARK, "size_px": 18})],
        [("Mỗi nhánh có queue, ring 4096 mẫu và worker CSV riêng.", {"size_px": 15.5})],
        [("Timer theo deadline", {"bold": True, "color": HUST_DARK, "size_px": 18})],
        [("Auth, heartbeat, ACK và telemetry stale.", {"size_px": 15.5})],
    ], size_px=15.5, line_spacing=1.08, space_after=2)
    fw.add_callout(s, 52, 515, 1176, 68, [
        [("SIGHUP", {"bold": True, "color": HUST_DARK}),
         (" reload timeout/failsafe; CSV flush mỗi mẫu, xoay 64 MiB; ring 4096 mẫu/nhánh; UDP telemetry lỗi không làm đứt phiên TCP.", {})]
    ], size_px=16)


def add_bridge(prs):
    s = add_content(prs, "III. Bridge PX4 & hiển thị mô phỏng", 9)
    add_simple_box(s, 52, 170, 250, 76, "Server · lệnh v1", size_px=18)
    add_simple_box(s, 440, 165, 260, 86, "Bridge UAV", size_px=20,
                   fill=WHITE, line=LINE)
    add_simple_box(s, 850, 170, 300, 76, "PX4 SIH", size_px=20,
                   fill=WHITE, line=LINE)
    add_simple_box(s, 850, 330, 300, 64, "Hawkeye", size_px=19,
                   fill=SOFT_RED, line=PINK_LINE)
    add_arrow_shape(s, 303, 204, 136, 10, both=True)
    fw.add_text(s, 305, 170, 132, 22, "TCP v1", size_px=14, bold=True,
                color=HUST_DARK, align=PP_ALIGN.CENTER)
    add_arrow_shape(s, 701, 204, 148, 10, both=True)
    fw.add_text(s, 703, 170, 144, 22, "MAVLink", size_px=14, bold=True,
                color=HUST_DARK, align=PP_ALIGN.CENTER)
    add_arrow_shape(s, 992, 248, 16, 80, direction="updown")
    fw.add_text(s, 1016, 270, 110, 24, "MAVLink", size_px=14, bold=True,
                color=HUST_DARK)
    fw.add_callout(s, 52, 432, 1176, 100, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Bridge chuyển lệnh v1 ↔ MAVLink; chuyển trạng thái PX4 ↔ telemetry v1.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Web nhận dữ liệu qua server; Hawkeye nhận MAVLink riêng từ PX4 SIH.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Mốc mặt đất giúp Hawkeye hiển thị ALT ~0.0 m khi landed; chế độ Hold vẫn có thể GOTO.", {})],
    ], size_px=16, pad=16)


def add_timeout(prs):
    s = add_content(prs, "III. Server: timeout, quyền USER & failsafe", 10)
    rows = [
        ["Thành phần", "Cơ chế"],
        ["Server",
         "Không USER 5 s hoặc UAV không PONG 4.5 s → gửi LAND qua TCP (user_loss_ms / pong_loss_ms)."],
        ["Lệnh & ACK",
         "Pending quá command_ms (mặc định 5 s) → ACK ERR_BUSY; UAV offline → ERR_UAV_OFFLINE; heartbeat timeout 6 s → ngắt client."],
        ["Quyền USER",
         "Mỗi nhánh có 1 USER giữ quyền điều khiển; phiên khác nhận ACK ERR_UNAUTHORIZED=3; nhả quyền khi USER/UAV ngắt; failsafe LAND không bị khóa."],
        ["ESP32",
         "PING yếu 4.5 s, mất TCP/Wi-Fi hoặc watchdog 500 ms → hạ cánh tại chỗ; chỉ khi armed, không cắt motor ngay."],
    ]
    fw.add_table(s, 52, 140, 1176, [210, 966], [38, 62, 62, 68, 62], rows,
                 font_px=16, header_px=16, bold_first_col=True)
    fw.add_callout(s, 52, 480, 1176, 70, [
        [("Failsafe ưu tiên hạ cánh tại chỗ; ", {}),
         ("telemetry UDP lỗi không đóng phiên TCP; ", {}),
         ("cấu hình reload bằng SIGHUP.", {})]
    ], size_px=16.5)


def _add_center_lines(slide, x, y, w, h, lines, *, fill=SOFT_RED,
                      line=PINK_LINE, pad=5):
    shape = fw.add_rect(slide, x, y, w, h, fill=fill, line=line, radius=True)
    tf = shape.text_frame
    tf.word_wrap = True
    tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    tf.margin_left = tf.margin_right = fw.X(pad)
    tf.margin_top = tf.margin_bottom = fw.X(2)
    for i, (text, size_px, bold, color) in enumerate(lines):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.alignment = PP_ALIGN.CENTER
        p.line_spacing = 1.0
        r = p.add_run()
        r.text = text
        r.font.name = FONT
        r.font.size = fw.F(size_px)
        r.font.bold = bold
        r.font.color.rgb = color
    return shape


def _add_code_box(slide, x, y, w, h, lines, *, size_px=15, align=PP_ALIGN.LEFT):
    shape = fw.add_rect(slide, x, y, w, h, fill=INK, radius=True)
    tf = shape.text_frame
    tf.word_wrap = True
    tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    tf.margin_left = tf.margin_right = fw.X(12)
    tf.margin_top = tf.margin_bottom = fw.X(3)
    for i, text in enumerate(lines):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.alignment = align
        p.line_spacing = 1.05
        r = p.add_run()
        r.text = text
        r.font.name = fw.MONO
        r.font.size = fw.F(size_px)
        r.font.color.rgb = WHITE
    return shape


def add_client_architecture(prs):
    s = add_content(prs, "V. Client C99 — Kiến trúc & kênh truyền", 19)
    fw.add_text(s, 52, 94, 1176, 42, [
        [("Phạm vi Thành viên 3 (user/client_c/): ", {}),
         ("mở duy nhất 1 kết nối TCP :8080 tới Central Server", {"bold": True}),
         ("; web offline, 0 CDN.", {})]
    ], size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    fw.add_text(s, 52, 132, 800, 20, "PHÍA CLIENT — user/client_c/ (C99 thuần + HTML/Canvas)",
                size_px=13.5, bold=True, color=HUST_DARK, line_spacing=1)
    boxes = [
        (52, 240, "web/index.html", "Radar Canvas 2D · offline · 0 CDN"),
        (317, 260, "web_main.c", "HTTP + SSE :8088 · 12 callbacks"),
        (602, 300, "uav_client.c", "uav_protocol.c · sha256.c · TCP :8080"),
        (927, 300, "Server trung tâm", "C Linux epoll · xử lý & định tuyến"),
    ]
    for x, w, title, sub in boxes:
        fw.add_node(s, x, 158, w, 96, title, sub, soft=(title == "Server trung tâm"),
                    title_px=18, sub_px=14)
    for x in (292, 577, 902):
        add_arrow_shape(s, x, 200, 25, 10, both=True)
    fw.add_callout(s, 52, 274, 1176, 54, [
        [("Kênh nội bộ: ", {"bold": True, "color": HUST_DARK}),
         ("Browser ↔ web_main.c là REST/SSE :8088; web_main.c ↔ uav_client.c qua 12 callback; uav_client.c ↔ Server là một socket TCP :8080.", {})]
    ], size_px=15)
    add_card(s, 52, 344, 573, 232, "Kênh TCP :8080 (Client ↔ Server)", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Tin cậy & đúng thứ tự: xác thực, lệnh bay (ARM/TAKEOFF/GOTO/WAYPOINT), CMD_ACK và HISTORY_RES không được mất gói.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Lưu lượng nhẹ: telemetry 20 Hz × 66 B ≈ 1,32 KB/s (header 12 + nhánh 2 + mẫu 52).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Một socket duy nhất: dùng chung cho cả chiều gửi lệnh và nhận dữ liệu đẩy 20 Hz.", {})],
    ], title_px=18, body_px=15.2)
    add_card(s, 655, 344, 573, 232, "Phân tách vai trò phía Client C99", [
        [("• ", {"color": HUST_RED, "bold": True}), ("web/index.html: hiển thị Radar 2D, thông số bay và gửi thao tác bấm nút.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("web_main.c: cầu nối HTTP REST / SSE nội bộ tại cổng :8088 để trình duyệt giao tiếp.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("uav_client / uav_protocol: đóng gói khung 12 B, SHA-256 và luồng TCP socket :8080.", {})],
    ], title_px=18, body_px=15.2)


def add_client_framing(prs):
    s = add_content(prs, "V. Client C99 — Khung 12 B & chống phân mảnh TCP", 20)
    fw.add_text(s, 52, 94, 1176, 38,
                "Mọi gói TCP mở đầu bằng Header 12 byte big-endian; kiểm tra magic/version/len trước khi đọc payload.",
                size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    segs = [
        (52, 150, "magic", "0xBEEF", "2 B · offset 0..1"),
        (212, 150, "version", "0x01", "1 B · offset 2"),
        (372, 180, "msg_type", "OpCode", "1 B · offset 3"),
        (562, 220, "seq", "thứ tự gói", "4 B · offset 4..7"),
        (792, 436, "payload_len", "0..65,535 B", "4 B · offset 8..11"),
    ]
    for x, w, title, value, offset in segs:
        _add_center_lines(s, x, 145, w, 84, [
            (title, 15.5, True, HUST_DARK),
            (value, 16, True, INK),
            (offset, 13, False, MUTED),
        ])
    fw.add_callout(s, 52, 246, 1176, 44, [
        [("Theo sau Header là payload nhị phân 0..65.535 byte — toàn bộ gói đóng liền 1 mảng byte trước khi gửi.", {})]
    ], size_px=15.5)
    add_card(s, 52, 310, 573, 248, "Chống cắt / dính gói TCP — đọc 2 nhịp", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Byte-stream: một lần recv() có thể chỉ nhận nửa gói hoặc dính luôn phần đầu gói kế tiếp.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Nhịp 1 — 12 B header: uav_recv_exact() lặp recv() tới đủ 12 B; kiểm tra magic=0xBEEF, version=1, len ≤ 65535.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Nhịp 2 — payload_len byte: đọc đúng số byte payload; phần dư gói sau nằm nguyên trong buffer OS.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Fail-fast khi lệch khung: sai header → đóng socket ngay, không quét tìm 0xBEEF để tránh false sync.", {})],
    ], title_px=18.5, body_px=15.2)
    add_card(s, 655, 310, 573, 248, "Độc lập CPU & tránh lỗi endianness", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Không ép kiểu packed struct: tránh khác biệt padding GCC/MinGW/MSVC và lỗi unaligned access giữa các kiến trúc CPU.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Dịch bit tường minh: uav_be16/32/64 ghi/đọc trực tiếp trên uint8_t * theo chuẩn Big-Endian.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Thực tế ABI trong RAM: uav_telemetry_t trên dây 52 B, trong RAM 56 B (có _pad[4] căn bội số 8).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Chuẩn C99 thuần: biên dịch sạch 0 warning với -Wall -Wextra -std=c99.", {})],
    ], title_px=18.5, body_px=15.2)


def add_client_auth(prs):
    s = add_content(prs, "V. Client C99 — Xác thực Challenge–Response SHA-256", 21)
    fw.add_text(s, 52, 94, 1176, 38,
                "Chạy tuần tự đồng bộ trên luồng nền trước khi vào vòng lặp select() 50 ms (uav_client.c).",
                size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    rect = fw.add_rect(s, 52, 145, 590, 430, fill=WHITE, line=LINE, radius=True)
    fw.add_text(s, 68, 155, 550, 30, "Trình tự 5 bước kết nối & khởi tạo phiên",
                size_px=18.5, bold=True, color=HUST_DARK, line_spacing=1.0)
    steps = [
        ("Mở kết nối TCP (timeout 5 s)", "non-blocking; select() 5 s; kiểm tra getsockopt(SO_ERROR) == 0."),
        ("Nhận AUTH_CHALLENGE (0x01)", "Server gửi nonce[16] ngẫu nhiên mới cho mỗi phiên (bắt buộc đúng 16 B)."),
        ("Gửi AUTH_REQ (0x02, seq = 1)", "role=2 (USER); id_len; id ASCII; digest[32] (tổng 34 + id_len B)."),
        ("Nhận AUTH_RES (0x03) / ERROR (0x7F)", "status=0 (18 B) → token[16]; SSE event auth; lỗi → đóng phiên."),
        ("Tự gửi SUBSCRIBE (seq=2) & GET_STATUS (seq=3)", "bật subscribed=1; watchdog 3 s."),
    ]
    for i, (head, desc) in enumerate(steps):
        y = 192 + i * 72
        badge = s.shapes.add_shape(MSO_SHAPE.OVAL, fw.X(70), fw.X(y + 2), fw.X(26), fw.X(26))
        badge.fill.solid()
        badge.fill.fore_color.rgb = HUST_RED
        badge.line.fill.background()
        badge.shadow.inherit = False
        _strip_style(badge)
        tf = badge.text_frame
        tf.margin_left = tf.margin_right = tf.margin_top = tf.margin_bottom = 0
        tf.vertical_anchor = MSO_ANCHOR.MIDDLE
        p = tf.paragraphs[0]
        p.alignment = PP_ALIGN.CENTER
        r = p.add_run()
        r.text = str(i + 1)
        r.font.name = FONT
        r.font.size = fw.F(14)
        r.font.bold = True
        r.font.color.rgb = WHITE
        fw.add_text(s, 108, y, 500, 64, [
            [(head, {"bold": True, "color": INK, "size_px": 15.5})],
            [(desc, {"color": MUTED, "size_px": 14})],
        ], size_px=14, line_spacing=1.03)
    add_card(s, 670, 145, 558, 215, "Công thức & bảo mật", [], title_px=18.5)
    _add_code_box(s, 686, 188, 526, 62, [
        "key    = SHA256(salt[16B] || password)",
        "digest = SHA256(nonce[16B] || key[32B])",
    ], size_px=15)
    fw.add_text(s, 686, 262, 526, 88, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Không lộ mật khẩu: mật khẩu gốc không bao giờ truyền trên dây.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Chống replay: nonce[16] mới mỗi phiên → digest khác nhau.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("FIPS 180-4 thuần C99: sha256.c (tùy chọn OpenSSL).", {})],
    ], size_px=14.2, line_spacing=1.08, space_after=2)
    add_card(s, 670, 375, 558, 200, "Quy ước đánh số sequence ID (seq)", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Cố định seq 1..3: AUTH_REQ (1), SUBSCRIBE (2), GET_STATUS (3).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Lệnh điều khiển từ 4: c->seq=3 → next_seq() bắt đầu 4; tràn 32-bit bỏ qua 0.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Ghép cặp phản hồi: CMD_ACK & HISTORY_RES theo seq; PONG copy seq.", {})],
    ], title_px=18, body_px=15)


def add_client_branches(prs):
    s = add_content(prs, "V. Client C99 — Tách nhánh thật/mô phỏng (0x60 / 0x61)", 22)
    fw.add_text(s, 52, 94, 1176, 38,
                "Client mở rộng tầng giao tiếp để theo dõi song song nhánh thật (uav01) và nhánh mô phỏng (uav01-sim).",
                size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    add_card(s, 52, 145, 573, 245, "Chiều nhận — SUBSCRIBE uav_id=0 & 0x60", [
        [("• ", {"color": HUST_RED, "bold": True}), ("SUBSCRIBE (0x22): uav_id ∈ {0,1,2} — 0 = cả 2 nhánh, 1 = thật (uav01), 2 = mô phỏng (uav01-sim).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("BRANCH_MESSAGE (0x60, S→C): thêm phong bì 2 B trước bản tin gốc: branch(1=REAL,2=SIM) | inner_op | payload.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Tự chọn chế độ: uav_client_create() đặt uav_id=0 khi có callback on_branch_message.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Gắn nhãn SSE: cb_branch_message() giải mã và chèn \"branch\": 1|2 vào JSON.", {})],
    ], title_px=18, body_px=15)
    add_card(s, 655, 145, 573, 245, "Chiều gửi — ROUTED_COMMAND 0x61", [
        [("• ", {"color": HUST_RED, "bold": True}), ("uav_client_send_targeted(): bọc lệnh 0x10..0x16 & 0x18 vào khung 0x61 có phong bì 2 B: targets(1=REAL,2=SIM) | inner_op | payload.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Server xử lý mặt nạ đích: chỉ chấp nhận 1 hoặc 2 (từ chối targets=3) và chuyển đúng nhánh.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Client nhận ACK lỗi ERR_UNAUTHORIZED=3 để hiển thị khi server từ chối; lệnh cũ mặc định SIM.", {})],
    ], title_px=18, body_px=15)
    _add_code_box(s, 52, 410, 1176, 122, [
        "Ví dụ đọc byte Wireshark — SUBSCRIBE 2 nhánh (seq=2, uav_id=0, rate_hz=0) · 17 byte Big-Endian",
        "Header (12B):  BE EF | 01 | 22 | 00 00 00 02 | 00 00 00 05",
        "Payload (5B):  00 00 00 00 | 00     uav_id=0, rate=0 (20 Hz)",
    ], size_px=15.5)


def add_client_telemetry(prs):
    s = add_content(prs, "V. Client C99 — Telemetry 52 B & các nhóm OpCode", 23)
    fw.add_text(s, 52, 94, 1176, 38,
                "Không truyền float qua mạng — dùng số nguyên Big-Endian để đồng nhất dữ liệu giữa Client và Server.",
                size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    fw.add_text(s, 52, 132, 620, 20, "TELEMETRY_PUSH (0x21) — 52 BYTE TRÊN DÂY",
                size_px=14.5, bold=True, color=HUST_DARK, line_spacing=1)
    fw.add_table(s, 52, 158, 620, [95, 215, 310], [30, 34, 34, 34, 34, 34, 34], [
        ["Offset", "Trường / Nhóm", "Kiểu & quy đổi"],
        ["0..7", "timestamp_ms", "u64 · epoch ms"],
        ["8..19", "lat_e7, lon_e7, alt", "3×i32 · ~1.1 cm / cm"],
        ["20..29", "roll/pitch/yaw/spd", "i16/u16 · 0.01° · cm/s"],
        ["30..35", "pin, mode, flags…", "mV, GPS sats, RSSI dBm"],
        ["36..45", "5 cảm biến môi trường", "°C, %, hPa, PM2.5, gió"],
        ["46..51", "x_cm, y_cm, res[2]", "2×i16 (bit4) + 2 B 0"],
    ], font_px=14, header_px=14)
    fw.add_callout(s, 52, 410, 620, 86, [
        [("• ", {"color": HUST_RED, "bold": True}), ("battery_mv: uav_proto_battery_percent() tự nội suy % pin 1S/3S.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("flags: bit0=ARMED, bit1=GPS_FIX, bit2=RTL, bit3=LOW_BAT, bit4=LOCAL_POS.", {})],
    ], size_px=14.5, pad=12)
    fw.add_text(s, 690, 132, 538, 20, "NHÓM LỆNH, HEARTBEAT & TRUY VẤN",
                size_px=14.5, bold=True, color=HUST_DARK, line_spacing=1)
    fw.add_table(s, 690, 158, 538, [105, 180, 253], [30] + [27] * 11, [
        ["OpCode", "Tên bản tin", "Payload & cơ chế"],
        ["0x10..12", "TAKEOFF/LAND/RTL", "0 B · lệnh nhanh"],
        ["0x13", "CMD_GOTO", "12 B (lat_e7, lon_e7, alt_cm)"],
        ["0x14", "CMD_ARM", "0 B · toggle bật/tắt motor"],
        ["0x15", "CMD_WAYPOINT", "2 + 20×N B (1 ≤ N ≤ 50)"],
        ["0x16", "CMD_SET_MODE", "1 B (0=AUTO, 1=HOLD, 2=MAN)"],
        ["0x17", "CMD_ACK (S→C)", "7 B (status|type|cmd_seq)"],
        ["0x18", "CMD_CALIB", "0 B · chỉ targets=1 (DISARM)"],
        ["0x30/31", "PING / PONG", "0 B · copy nguyên seq"],
        ["0x40/41", "STATUS / RES", "0 B → 55 B (snapshot + mode)"],
        ["0x42/43", "HISTORY / RES", "Chunk ≤ 64 mẫu · chốt N=0"],
        ["0x50/7F", "EVENT / ERROR", "Mã + chuỗi ASCII độ dài N"],
    ], font_px=13.2, header_px=13.5)
    fw.add_callout(s, 52, 525, 1176, 56, [
        [("Fixed-point big-endian: ", {"bold": True, "color": HUST_DARK}),
         ("mọi trường được ghi/đọc trực tiếp trên uint8_t *; HISTORY_RES chia chunk ≤ 64 mẫu để tránh khung quá lớn.", {})]
    ], size_px=15.5)


def add_client_threading(prs):
    s = add_content(prs, "V. Client C99 — Luồng gửi (send queue) & nhận (select 50 ms)", 24)
    fw.add_text(s, 52, 94, 1176, 38,
                "Duy nhất luồng nền client_thread_fn() sở hữu socket TCP — tránh đan xen byte và không treo giao diện.",
                size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    add_card(s, 52, 145, 573, 430, "Pha 1 — Chiều gửi (FIFO send queue)", [], title_px=18.5)
    add_simple_box(s, 72, 190, 533, 44, "HTTP handler → next_seq() → queue_push_frame() → uav_send_all()",
                   size_px=14, fill=BLUE_BG, line=RGBColor(0xDB, 0xEA, 0xFE))
    fw.add_text(s, 68, 248, 540, 300, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Producer (HTTP thread): đóng gói trọn khung 12 B + payload ngoài mutex; khóa queue_mu cực ngắn móc vào q_tail và trả seq ngay.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Consumer (Thread C): đầu mỗi vòng lặp queue_pop() lấy node, nhả queue_mu trước khi gọi uav_send_all().", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Độ trễ gửi lệnh: tối đa 50 ms khi mạng im ắng, gần như tức thời khi Server đẩy telemetry 20 Hz.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Không deadlock: 2 mutex độc lập (queue_mu & state_mu), không bao giờ khóa lồng nhau.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("An toàn socket Linux: dùng MSG_NOSIGNAL (tránh SIGPIPE) và thử lại khi errno == EINTR.", {})],
    ], size_px=14.8, line_spacing=1.08, space_after=3)
    add_card(s, 655, 145, 573, 430, "Pha 2 — Chiều nhận (select 50 ms & watchdog)", [], title_px=18.5)
    add_simple_box(s, 675, 190, 533, 44, "select(sock, 50 ms) → uav_recv_frame() → switch(msg_type)",
                   size_px=14, fill=BLUE_BG, line=RGBColor(0xDB, 0xEA, 0xFE))
    fw.add_text(s, 670, 248, 540, 300, [
        [("• ", {"color": HUST_RED, "bold": True}), ("sel == 0 (timeout 50 ms): kiểm tra watchdog mất sóng ≥ 3000 ms rồi quay lại xả send queue (CPU ~0% lúc rảnh).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("sel > 0 (thức dậy ngay): đọc 1 frame vào rx_buf (65,535 B trên heap) rồi rẽ nhánh callback lên web_main.c.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Ưu tiên PING → PONG: trả thẳng bằng uav_send_all() (không chờ queue) để giữ heartbeat.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Hồi phục watchdog: nhận TELEMETRY_PUSH (0x21 / 0x60) hoặc STATUS_RES OK sẽ làm mới mốc thời gian.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Ngắt kết nối tức thì: shutdown(SHUT_RDWR) trong state_mu để đánh thức select() mà không close() chéo luồng.", {})],
    ], size_px=14.8, line_spacing=1.08, space_after=3)


def add_client_web(prs):
    s = add_content(prs, "V. Client C99 — Giao diện web & triển khai", 25)
    fw.add_text(s, 52, 94, 1176, 38,
                "Trình duyệt không mở được raw TCP socket nên C99 nhúng sẵn HTTP + SSE server nội bộ tại :8088.",
                size_px=18.5, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.08)
    add_card(s, 52, 145, 360, 380, "Cầu nối HTTP / SSE :8088", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Đẩy sự kiện 20 Hz: 12 callback cb_* (gồm cb_branch_message) đẩy JSON qua GET /api/events.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Nhận lệnh REST: /api/cmd/* kiểm tra trường \"targets\" (sai → từ chối) trước khi gửi xuống C core.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("An toàn phiên: kiểm tra session_id tăng dần để loại bỏ callback trễ từ phiên cũ.", {})],
    ], title_px=17.5, body_px=15)
    add_card(s, 440, 145, 360, 380, "Giao diện HTML / Canvas 2D", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Chọn nhánh & đích: đích chỉ nhận 1 hoặc 2 (mặc định SIM), tự đồng bộ nhánh hiển thị (uav01 / uav01-sim).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Bước bay & Radar: 1–5 cm nhánh thật, 1–500 cm mô phỏng; Radar đổi phạm vi 10–100 m (mặc định 25 m).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Thao tác nhanh: phím Space bật/tắt ARM; nút Calib (0x18) khi nhánh thật DISARM; Waypoint & ACK theo seq.", {})],
    ], title_px=17.5, body_px=15)
    add_card(s, 828, 145, 400, 380, "Đóng gói & Kiểm thử", [
        [("• ", {"color": HUST_RED, "bold": True}), ("Độc lập 100% C99: 1 file chạy duy nhất phục vụ web/index.html offline (0 thư viện ngoài, 0 CDN).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Đa nền tảng: platform.c bọc Winsock2 / CRITICAL_SECTION (Windows) và POSIX / pthread (Linux).", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Trạng thái test: biên dịch 0 warning (-Wall -Wextra -std=c99), đạt 4/4 bài test lõi C.", {})],
    ], title_px=17.5, body_px=15)
    fw.add_callout(s, 52, 545, 1176, 64, [
        [("Chạy nhanh: ", {"bold": True, "color": HUST_DARK}),
         ("Windows user/client_c/start.bat · Linux/WSL make test && ./build/uav_gcs_web · Mở http://127.0.0.1:8088", {"font": fw.MONO})]
    ], size_px=15)


FW_HEADERS = {
    "1. Tổng quan firmware & phân tách tác vụ": "IV. Firmware ESP32 — Tổng quan & phân tách tác vụ",
    "2. Luồng dữ liệu cảm biến & phối hợp giữa các task": "IV. Firmware ESP32 — Luồng dữ liệu cảm biến & phối hợp",
    "3. Các bộ lọc tiêu biểu": "IV. Firmware ESP32 — Các bộ lọc tiêu biểu",
    "4. Điều khiển & phối hợp nhận lệnh/setpoint": "IV. Firmware ESP32 — Điều khiển & setpoint",
    "5. Kết nối Server: TCP cho điều khiển, UDP cho telemetry": "IV. Firmware ESP32 — Kết nối Server: TCP/UDP",
    "6. Gói telemetry & failsafe khi liên kết yếu": "IV. Firmware ESP32 — Telemetry 52 B & failsafe",
    "7. Khó khăn thiết kế (1): real-time & cảm biến": "IV. Firmware ESP32 — Khó khăn thiết kế (1): real-time & cảm biến",
    "8. Khó khăn thiết kế (2): Wi-Fi, an toàn & tài nguyên": "IV. Firmware ESP32 — Khó khăn thiết kế (2): Wi-Fi, an toàn & tài nguyên",
}


def _replace_shape_text(shape, text):
    p = shape.text_frame.paragraphs[0]
    if p.runs:
        p.runs[0].text = text
        for r in p.runs[1:]:
            r.text = ""
    else:
        p.text = text


def copy_firmware_slide(prs, src_slide, old_page, new_page):
    s = fw.add_slide(prs, "hust-red-169-content-full.png")
    for shape in src_slide.shapes:
        if shape.shape_type == MSO_SHAPE_TYPE.PICTURE:
            continue
        s.shapes._spTree.append(copy.deepcopy(shape._element))
    for shape in s.shapes:
        if not shape.has_text_frame:
            continue
        text = shape.text_frame.text
        if text in FW_HEADERS:
            _replace_shape_text(shape, FW_HEADERS[text])
        elif text == str(old_page) and shape.left > fw.X(1100) and shape.top > fw.X(650):
            _replace_shape_text(shape, str(new_page))
    return s


def add_testing(prs):
    s = add_content(prs, "VI. Kiểm thử & Demo", 26)
    fw.add_text(s, 52, 108, 560, 22, "KIỂM THỬ TOÀN HỆ THỐNG", size_px=14,
                bold=True, color=HUST_DARK, line_spacing=1)
    fw.add_text(s, 52, 138, 560, 300, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Giao thức & định tuyến: TCP phân mảnh, reconnect, timeout; ACK đúng người gửi và đúng nhánh.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Dữ liệu hai nguồn độc lập: lịch sử, UDP và CSV tách nguồn; kiểm tra biên 64 mẫu và xoay CSV 64 MiB.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Tích hợp web C, client C99 và PX4 SIH: cất/hạ cánh và sáu hướng; server, bridge, PX4 chạy xuyên suốt.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Có kiểm tra ASan/UBSan cho server; tách kết quả đã thử và kịch bản cần chạy lại; không suy diễn mô phỏng thành bay thật.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Client C99: biên dịch 0 warning, đạt 4/4 test lõi; web offline 0 CDN.", {})],
    ], size_px=16.5, line_spacing=1.12, space_after=5)
    fw.add_text(s, 650, 108, 578, 22, "DEMO TOÀN HỆ THỐNG Ở CHẾ ĐỘ SIM", size_px=14,
                bold=True, color=HUST_DARK, line_spacing=1)
    steps = [
        "Kết nối: khởi động PX4, Hawkeye, server, bridge và web C; đăng nhập, chọn nguồn PX4 và đích Chỉ mô phỏng.",
        "Bay mô phỏng: ARM, TAKEOFF, chờ telemetry; thử từng hướng bước 100 cm và đối chiếu radar/Hawkeye.",
        "Hạ và kiểm tra: LAND, đợi LANDED rồi xem ACK theo nguồn và CSV mô phỏng; không gửi lệnh tới drone thật trong demo này.",
    ]
    for i, step in enumerate(steps, 1):
        fw.add_num_item(s, 650, 136 + (i - 1) * 102, 578, i,
                        [(" ", {}), (step, {})], h=92, size_px=16.5)
    fw.add_callout(s, 52, 490, 1176, 68, [
        [("Demo chỉ ở chế độ SIM; ", {}),
         ("không gửi lệnh tới drone thật.", {"bold": True}),
         (" Kết quả mô phỏng không thay thế kiểm chứng trên board thật.", {})]
    ], size_px=16.5)


def add_conclusion(prs):
    s = add_content(prs, "VII. Kết luận", 27)
    fw.add_text(s, 52, 110, 1176, 52, [
        [("Hệ thống 3 lớp UAV – Server – Client đã khép kín: ", {}),
         ("điều khiển có đích, ACK tin cậy, telemetry theo nguồn và failsafe hạ cánh tại chỗ.", {"bold": True})]
    ], size_px=20, color=RGBColor(0x37, 0x41, 0x51), line_spacing=1.12)
    fw.add_text(s, 76, 176, 1120, 310, [
        [("• ", {"color": HUST_RED, "bold": True}), ("Giao thức v1: ", {"bold": True}),
         ("khung 12 B, xác thực SHA-256, token phiên; TCP cho lệnh/ACK/heartbeat, UDP cho telemetry 20 Hz.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Server C: ", {"bold": True}),
         ("epoll một luồng, ring 4096 mẫu, worker CSV theo nhánh; gateway HTTP/SSE; khóa quyền điều khiển 1 USER/nhánh; hỗ trợ 2 nhánh REAL/SIM.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Firmware ESP32: ", {"bold": True}),
         ("Mahony + 2 EKF, LPF/notch, cascade PID 250 Hz; telemetry pin/RSSI/vị trí local; calib TCP; failsafe cục bộ.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Client C99: ", {"bold": True}),
         ("một socket TCP :8080, send queue + select 50 ms, auth SHA-256, SSE 20 Hz; web offline 0 CDN, 0 warning, 4/4 test lõi.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Đã kiểm thử: ", {"bold": True}),
         ("giao thức/định tuyến, TCP phân mảnh/reconnect/timeout, dữ liệu hai nguồn, demo SIM xuyên suốt.", {})],
        [("• ", {"color": HUST_RED, "bold": True}), ("Hạn chế & hướng tiếp theo: ", {"bold": True}),
         ("chưa có GPS/RTL/waypoint trên phần cứng; landing open-loop ~3 s; cần kiểm chứng trên board thật và tinh chỉnh bộ lọc/PID.", {})],
    ], size_px=18, line_spacing=1.1, space_after=4)
    fw.add_callout(s, 52, 500, 1176, 68, [
        [("Điểm cốt lõi: ", {"bold": True, "color": HUST_DARK}),
         ("phân tách lớp cảm biến – ước lượng – điều khiển – mạng giúp hệ thống vừa đủ nhanh, vừa an toàn khi làm việc qua Wi-Fi.", {})]
    ], size_px=16.5)


def build():
    prs = fw.new_prs()
    add_title_slide(prs)
    add_agenda(prs)
    add_overview(prs)
    add_architecture(prs)
    add_protocol_frame(prs)
    add_auth_session(prs)
    add_command_ack(prs)
    add_server(prs)
    add_bridge(prs)
    add_timeout(prs)

    fw_prs = Presentation(str(FW_PPTX))
    fw_slides = list(fw_prs.slides)
    # Copy firmware content slides 2..9 (old pages 2..9) into pages 11..18.
    for i, old_page in enumerate(range(2, 10), start=1):
        copy_firmware_slide(prs, fw_slides[i], old_page, 10 + i)

    add_client_architecture(prs)
    add_client_framing(prs)
    add_client_auth(prs)
    add_client_branches(prs)
    add_client_telemetry(prs)
    add_client_threading(prs)
    add_client_web(prs)

    add_testing(prs)
    add_conclusion(prs)
    fw.add_slide(prs, "hust-red-169-end.png")
    prs.save(OUTPUT)
    print(f"OK: {OUTPUT} ({len(prs.slides)} slides)")


if __name__ == "__main__":
    build()
