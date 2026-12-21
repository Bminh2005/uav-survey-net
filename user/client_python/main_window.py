"""
Giao diện chính (MainWindow) của Ứng dụng Trạm Mặt Đất - Ground Control Station (Thành viên 3).
Tương thích trực tiếp 100% với Server C v1 (`server/docs/PROTOCOL.md`, `server/src/tcp_server.c`):
- Khu vực 1: Kết nối TCP v1 (IP, Port 8080, ID, Password + Hiện/Ẩn, Salt hex).
- Khu vực 2: Telemetry Dashboard 20Hz (qua TCP TELEMETRY_PUSH) gồm:
    + Chế độ bay (0..6), cờ trạng thái (ARMED, GPS FIX, SAFE RTL, LOW BATT), Satellites, RSSI.
    + Thông số động học: Độ cao (cm), Vận tốc (cm/s), Yaw/Heading, Roll, Pitch, Vị trí X/Y (cm).
    + 5 cảm biến môi trường: Nhiệt độ (°C), Độ ẩm (%), Áp suất (hPa), PM2.5 (µg/m³), Gió (cm/s).
    + Pin (mV + % ước lượng).
- Khu vực 3: Flight Control Pad & Radar 2D:
    + Nút FSM: ARM/DISARM (0x14), CẤT CÁNH (0x10), HẠ CÁNH (0x11), VỀ TRẠM RTL (0x12).
    + Chuyển chế độ bay: AUTO / HOLD / MANUAL (0x16), Truy vấn GET_STATUS (0x40) & GET_HISTORY (0x42).
    + Cụm phím điều hướng D-Pad (theo bước cm tùy chỉnh) & click Radar -> gửi CMD_GOTO (0x13).
    + Nhật ký giao thức hiển thị rõ CMD_ACK, EVENT và ERROR.
"""

from __future__ import annotations

import time
from datetime import datetime
from typing import List, Optional

from PyQt6.QtCore import Qt, pyqtSignal
from PyQt6.QtGui import QFont, QIntValidator
from PyQt6.QtWidgets import (
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QProgressBar,
    QPushButton,
    QVBoxLayout,
    QWidget,
)

from map_widget import MapPanelWidget, cm_to_e7, e7_to_cm
from network_worker import TcpClientWorker
from protocol import (
    DEFAULT_SALT_HEX,
    MAX_WAYPOINTS,
    CmdAckPayload,
    ErrorCode,
    ErrorPayload,
    EventCode,
    EventPayload,
    FlightMode,
    OpCode,
    SetModeValue,
    StatusResPayload,
    TelemetryPayload,
    WaypointItem,
)


class NumericLineEdit(QLineEdit):
    """
    Ô nhập số nguyên dựa trên QLineEdit giúp người dùng tự do bôi đen, xóa trắng (Backspace)
    và gõ số mới mượt mà, đồng thời cung cấp `.value()` / `.setValue()`.
    """

    valueChanged = pyqtSignal(int)

    def __init__(self, default_val: int, min_val: int = 1, max_val: int = 65535, parent=None) -> None:
        super().__init__(str(default_val), parent)
        self._default_val = default_val
        self._min_val = min_val
        self._max_val = max_val
        self.setValidator(QIntValidator(min_val, max_val, self))
        self.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.textChanged.connect(self._on_text_changed)

    def _on_text_changed(self, text: str) -> None:
        if text.strip().isdigit():
            self.valueChanged.emit(self.value())

    def value(self) -> int:
        text = self.text().strip()
        if not text or not text.lstrip("-").isdigit():
            return self._default_val
        val = int(text)
        return max(self._min_val, min(self._max_val, val))

    def setValue(self, val: int) -> None:
        clamped = max(self._min_val, min(self._max_val, int(val)))
        self.setText(str(clamped))


DARK_STYLESHEET = """
QMainWindow, QWidget {
    background-color: #0b1120;
    color: #e2e8f0;
    font-family: 'Segoe UI', Arial, sans-serif;
    font-size: 13px;
}
QGroupBox {
    border: 1px solid #1e293b;
    border-radius: 6px;
    margin-top: 8px;
    padding-top: 10px;
    font-weight: bold;
    color: #38bdf8;
    background-color: #0f172a;
}
QGroupBox::title {
    subcontrol-origin: margin;
    left: 10px;
    padding: 0 6px;
}
QLineEdit {
    background-color: #1e293b;
    border: 1px solid #334155;
    border-radius: 4px;
    padding: 4px 8px;
    color: #f8fafc;
}
QLineEdit:focus {
    border: 1px solid #38bdf8;
}
QPushButton {
    background-color: #1e293b;
    border: 1px solid #475569;
    border-radius: 5px;
    padding: 5px 10px;
    font-weight: 600;
    color: #f1f5f9;
}
QPushButton:hover:enabled {
    background-color: #334155;
    border-color: #38bdf8;
}
QPushButton:disabled {
    background-color: #0f172a;
    border-color: #1e293b;
    color: #475569;
}
QPlainTextEdit {
    background-color: #090d16;
    border: 1px solid #1e293b;
    border-radius: 4px;
    color: #94a3b8;
    font-family: 'Consolas', monospace;
    font-size: 12px;
}
QProgressBar {
    border: 1px solid #334155;
    border-radius: 4px;
    text-align: center;
    background-color: #1e293b;
    color: #ffffff;
    font-weight: bold;
    min-height: 22px;
}
"""


class MainWindow(QMainWindow):
    """Cửa sổ chính Ground Control Station (GCS Client v1 - Thành viên 3)."""

    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle("UAV Survey NET v1 - Trạm Điều Khiển Mặt Đất (Member 3)")
        self.resize(1240, 800)
        self.setStyleSheet(DARK_STYLESHEET)

        self.tcp_worker: Optional[TcpClientWorker] = None

        # Vị trí & trạng thái hiện tại của UAV (đơn vị chuẩn v1)
        self.current_lat_e7: int = 0
        self.current_lon_e7: int = 0
        self.current_alt_cm: int = 10
        self.target_alt_cm: int = 10
        self.salt_hex: str = DEFAULT_SALT_HEX
        self.is_uav_armed: bool = False
        self._local_pos_active: bool = False

        self.waypoints: List[WaypointItem] = []
        self.last_history: List[TelemetryPayload] = []
        self.is_authenticated: bool = False
        self.session_token: str = ""

        self._init_ui()
        self._set_controls_enabled(False)

    # ==================================================================
    # Khởi tạo Giao diện 3 khu vực
    # ==================================================================
    def _init_ui(self) -> None:
        central = QWidget()
        self.setCentralWidget(central)
        root_layout = QVBoxLayout(central)
        root_layout.setContentsMargins(10, 10, 10, 10)
        root_layout.setSpacing(8)

        # 1. KHU VỰC 1: Cấu hình kết nối TCP v1
        root_layout.addWidget(self._build_connection_panel())

        # Phần thân chia 2 cột
        body_layout = QHBoxLayout()
        body_layout.setSpacing(10)

        left_col = QVBoxLayout()
        left_col.setSpacing(8)
        left_col.addWidget(self._build_telemetry_dashboard())
        left_col.addWidget(self._build_flight_controller_pad())
        body_layout.addLayout(left_col, stretch=5)

        right_col = QVBoxLayout()
        right_col.setSpacing(8)
        right_col.addWidget(self._build_radar_and_log_panel())
        body_layout.addLayout(right_col, stretch=6)

        root_layout.addLayout(body_layout, stretch=1)

    def _build_connection_panel(self) -> QGroupBox:
        group = QGroupBox("1. KẾT NỐI SERVER v1 (TCP 8080 - Challenge-Response SHA-256)")
        layout = QHBoxLayout(group)
        layout.setSpacing(8)

        layout.addWidget(QLabel("IP:"))
        self.ip_input = QLineEdit("127.0.0.1")
        self.ip_input.setFixedWidth(105)
        layout.addWidget(self.ip_input)

        layout.addWidget(QLabel("TCP:"))
        self.tcp_port_input = NumericLineEdit(default_val=8080, min_val=1, max_val=65535)
        self.tcp_port_input.setFixedWidth(64)
        layout.addWidget(self.tcp_port_input)

        layout.addWidget(QLabel("User:"))
        self.device_id_input = QLineEdit("operator")
        self.device_id_input.setMaxLength(31)
        self.device_id_input.setFixedWidth(86)
        layout.addWidget(self.device_id_input)

        layout.addWidget(QLabel("Pass:"))
        self.secret_key_input = QLineEdit("user-demo")
        self.secret_key_input.setMaxLength(64)
        self.secret_key_input.setEchoMode(QLineEdit.EchoMode.Password)
        self.secret_key_input.setFixedWidth(96)
        layout.addWidget(self.secret_key_input)

        self.toggle_pwd_btn = QPushButton("Hiện")
        self.toggle_pwd_btn.setCheckable(True)
        self.toggle_pwd_btn.setFixedWidth(52)
        self.toggle_pwd_btn.setToolTip("Hiện hoặc ẩn mật khẩu")
        self.toggle_pwd_btn.toggled.connect(self._on_toggle_password)
        layout.addWidget(self.toggle_pwd_btn)

        self.connect_btn = QPushButton("Kết nối")
        self.connect_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #0284c7; border-color: #38bdf8; color: white; }"
        )
        self.connect_btn.clicked.connect(self.on_connect_clicked)
        layout.addWidget(self.connect_btn)

        self.disconnect_btn = QPushButton("Ngắt")
        self.disconnect_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #dc2626; border-color: #f87171; color: white; }"
        )
        self.disconnect_btn.setEnabled(False)
        self.disconnect_btn.clicked.connect(self.on_disconnect_clicked)
        layout.addWidget(self.disconnect_btn)

        self.conn_status_label = QLabel("DISCONNECTED")
        self.conn_status_label.setStyleSheet(
            "font-weight: bold; color: #f87171; padding: 4px 10px; "
            "background-color: #1e293b; border-radius: 4px;"
        )
        layout.addWidget(self.conn_status_label, stretch=1)

        return group

    def _on_toggle_password(self, checked: bool) -> None:
        if checked:
            self.secret_key_input.setEchoMode(QLineEdit.EchoMode.Normal)
            self.toggle_pwd_btn.setText("Ẩn")
        else:
            self.secret_key_input.setEchoMode(QLineEdit.EchoMode.Password)
            self.toggle_pwd_btn.setText("Hiện")

    def _build_telemetry_dashboard(self) -> QGroupBox:
        group = QGroupBox("2. THÔNG SỐ BAY THỜI GIAN THỰC (TCP TELEMETRY_PUSH 20Hz)")
        vbox = QVBoxLayout(group)
        vbox.setSpacing(6)

        # Nhãn chế độ bay + thanh huy hiệu trạng thái
        self.flight_mode_label = QLabel(FlightMode.DISARMED.label_vi())
        self.flight_mode_label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.flight_mode_label.setFont(QFont("Segoe UI", 11, QFont.Weight.Bold))
        self.flight_mode_label.setStyleSheet(
            "padding: 7px; border-radius: 5px; background-color: #1e293b; color: #38bdf8;"
        )
        vbox.addWidget(self.flight_mode_label)

        # Hàng trạng thái nhanh: ARMED, GPS FIX, Sats, RSSI
        badge_row = QHBoxLayout()
        badge_row.setSpacing(6)
        badge_style = (
            "font-family: 'Consolas', monospace; font-size: 12px; font-weight: bold; "
            "padding: 3px 8px; border-radius: 4px; background-color: #1e293b; color: #94a3b8;"
        )
        self.arm_badge = QLabel("DISARMED")
        self.arm_badge.setStyleSheet(badge_style)
        self.gps_badge = QLabel("NO GPS")
        self.gps_badge.setStyleSheet(badge_style)
        self.sats_label = QLabel("Sats: 0")
        self.sats_label.setStyleSheet(badge_style)
        self.rssi_label = QLabel("RSSI: 0 dBm")
        self.rssi_label.setStyleSheet(badge_style)

        for w in (self.arm_badge, self.gps_badge, self.sats_label, self.rssi_label):
            w.setAlignment(Qt.AlignmentFlag.AlignCenter)
            badge_row.addWidget(w, stretch=1)
        vbox.addLayout(badge_row)

        # Lưới thông số động học (2x3)
        grid = QGridLayout()
        grid.setSpacing(6)
        val_style = (
            "font-family: 'Consolas', monospace; font-size: 13px; font-weight: bold; "
            "color: #f8fafc; background-color: #1e293b; padding: 5px 6px; border-radius: 4px;"
        )

        self.alt_label = QLabel("0 cm (0.00m)")
        self.speed_label = QLabel("0 cm/s")
        self.yaw_label = QLabel("0.0° / 0.0°")
        self.roll_label = QLabel("0.0°")
        self.pitch_label = QLabel("0.0°")
        self.pos_est_label = QLabel("X:+0cm | Y:+0cm")

        for lbl in (
            self.alt_label,
            self.speed_label,
            self.yaw_label,
            self.roll_label,
            self.pitch_label,
            self.pos_est_label,
        ):
            lbl.setStyleSheet(val_style)

        items = [
            ("Độ cao (Alt):", self.alt_label, 0, 0),
            ("Vận tốc (GS):", self.speed_label, 0, 2),
            ("Yaw / Heading:", self.yaw_label, 1, 0),
            ("Vị trí ước tính:", self.pos_est_label, 1, 2),
            ("Nghiêng Roll:", self.roll_label, 2, 0),
            ("Chúc Pitch:", self.pitch_label, 2, 2),
        ]
        for text, widget, r, c in items:
            lbl = QLabel(text)
            lbl.setStyleSheet("color: #94a3b8; font-weight: 600;")
            grid.addWidget(lbl, r, c)
            grid.addWidget(widget, r, c + 1)
        vbox.addLayout(grid)

        # Thanh Pin (hiển thị % + mV)
        bat_row = QHBoxLayout()
        bat_lbl = QLabel("Pin:")
        bat_lbl.setStyleSheet("color: #94a3b8; font-weight: 600;")
        bat_row.addWidget(bat_lbl)
        self.battery_bar = QProgressBar()
        self.battery_bar.setRange(0, 100)
        self.battery_bar.setValue(100)
        self._update_battery_style(100, 12600, False)
        bat_row.addWidget(self.battery_bar, stretch=1)
        vbox.addLayout(bat_row)

        return group

    def _build_flight_controller_pad(self) -> QGroupBox:
        group = QGroupBox("3. BẢNG ĐIỀU KHIỂN BAY (FLIGHT CONTROL PAD v1)")
        vbox = QVBoxLayout(group)
        vbox.setSpacing(8)

        # Hàng 1: 4 nút Lệnh Chính (ARM/DISARM, TAKEOFF, LAND, RTL)
        action_row = QHBoxLayout()
        action_row.setSpacing(6)

        self.arm_btn = QPushButton("ARM\n(Bật ĐC)")
        self.arm_btn.setMinimumHeight(44)
        self.arm_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #0f766e; border-color: #2dd4bf; color: white; }"
        )
        self.arm_btn.clicked.connect(self.on_arm_clicked)
        action_row.addWidget(self.arm_btn)

        self.takeoff_btn = QPushButton("CẤT CÁNH\n(Takeoff)")
        self.takeoff_btn.setMinimumHeight(44)
        self.takeoff_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #15803d; border-color: #4ade80; color: white; }"
        )
        self.takeoff_btn.clicked.connect(self.on_takeoff_clicked)
        action_row.addWidget(self.takeoff_btn)

        self.land_btn = QPushButton("HẠ CÁNH\n(Land)")
        self.land_btn.setMinimumHeight(44)
        self.land_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #b45309; border-color: #fbbf24; color: white; }"
        )
        self.land_btn.clicked.connect(self.on_land_clicked)
        action_row.addWidget(self.land_btn)

        self.rtl_btn = QPushButton("VỀ TRẠM\n(RTL)")
        self.rtl_btn.setMinimumHeight(44)
        self.rtl_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #b91c1c; border-color: #f87171; color: white; }"
        )
        self.rtl_btn.clicked.connect(self.on_rtl_clicked)
        action_row.addWidget(self.rtl_btn)

        vbox.addLayout(action_row)

        # Hàng 2: Chọn chế độ (CMD_SET_MODE 0x16) & Truy vấn (GET_STATUS / GET_HISTORY)
        mode_row = QHBoxLayout()
        mode_row.setSpacing(6)
        mode_lbl = QLabel("Mode:")
        mode_lbl.setStyleSheet("color: #94a3b8; font-weight: 600;")
        mode_row.addWidget(mode_lbl)

        self.mode_auto_btn = QPushButton("AUTO")
        self.mode_auto_btn.clicked.connect(lambda: self.on_set_mode_clicked(SetModeValue.AUTO))
        self.mode_hold_btn = QPushButton("HOLD")
        self.mode_hold_btn.clicked.connect(lambda: self.on_set_mode_clicked(SetModeValue.HOLD))
        self.mode_manual_btn = QPushButton("MANUAL")
        self.mode_manual_btn.clicked.connect(lambda: self.on_set_mode_clicked(SetModeValue.MANUAL))

        self.get_status_btn = QPushButton("Trạng thái")
        self.get_status_btn.setToolTip("Gửi GET_STATUS (0x40)")
        self.get_status_btn.clicked.connect(self.on_get_status_clicked)

        self.get_history_btn = QPushButton("Lịch sử")
        self.get_history_btn.setToolTip("Gửi GET_HISTORY (0x42) lấy 50 mẫu gần nhất")
        self.get_history_btn.clicked.connect(self.on_get_history_clicked)

        for btn in (
            self.mode_auto_btn,
            self.mode_hold_btn,
            self.mode_manual_btn,
            self.get_status_btn,
            self.get_history_btn,
        ):
            mode_row.addWidget(btn)
        vbox.addLayout(mode_row)

        # Hàng 3: Cấu hình bước di chuyển (1..5 cm, mặc định 1 cm)
        step_row = QHBoxLayout()
        step_row.setSpacing(8)
        step_row.addWidget(QLabel("Bước ngang (1~5 cm):"))
        self.step_xy_cm_input = NumericLineEdit(default_val=1, min_val=1, max_val=5)
        self.step_xy_cm_input.setFixedWidth(56)
        self.step_xy_cm_input.valueChanged.connect(self._update_dpad_button_labels)
        step_row.addWidget(self.step_xy_cm_input)

        step_row.addSpacing(10)
        step_row.addWidget(QLabel("Bước độ cao (1~5 cm):"))
        self.step_alt_cm_input = NumericLineEdit(default_val=1, min_val=1, max_val=5)
        self.step_alt_cm_input.setFixedWidth(56)
        self.step_alt_cm_input.valueChanged.connect(self._update_dpad_button_labels)
        step_row.addWidget(self.step_alt_cm_input)
        step_row.addStretch()
        vbox.addLayout(step_row)

        # Hàng 4: Cụm phím D-Pad (CMD_GOTO 0x13)
        dpad_box = QGroupBox("Điều Khiển Theo Hướng Đi (Gửi CMD_GOTO 0x13)")
        dpad_layout = QHBoxLayout(dpad_box)
        dpad_layout.setSpacing(10)

        dir_grid = QGridLayout()
        dir_grid.setSpacing(6)

        dpad_btn_style = (
            "QPushButton:enabled { background-color: #1e293b; border: 1px solid #38bdf8; "
            "color: #e0f2fe; font-size: 13px; font-weight: bold; }"
            "QPushButton:hover:enabled { background-color: #0284c7; color: white; }"
        )

        self.btn_north = QPushButton()
        self.btn_north.setMinimumSize(90, 44)
        self.btn_north.setStyleSheet(dpad_btn_style)
        self.btn_north.clicked.connect(
            lambda: self.on_nudge_direction_cm(dx_east_cm=0.0, dy_north_cm=float(self.step_xy_cm_input.value()))
        )

        self.btn_south = QPushButton()
        self.btn_south.setMinimumSize(90, 44)
        self.btn_south.setStyleSheet(dpad_btn_style)
        self.btn_south.clicked.connect(
            lambda: self.on_nudge_direction_cm(dx_east_cm=0.0, dy_north_cm=-float(self.step_xy_cm_input.value()))
        )

        self.btn_west = QPushButton()
        self.btn_west.setMinimumSize(90, 44)
        self.btn_west.setStyleSheet(dpad_btn_style)
        self.btn_west.clicked.connect(
            lambda: self.on_nudge_direction_cm(dx_east_cm=-float(self.step_xy_cm_input.value()), dy_north_cm=0.0)
        )

        self.btn_east = QPushButton()
        self.btn_east.setMinimumSize(90, 44)
        self.btn_east.setStyleSheet(dpad_btn_style)
        self.btn_east.clicked.connect(
            lambda: self.on_nudge_direction_cm(dx_east_cm=float(self.step_xy_cm_input.value()), dy_north_cm=0.0)
        )

        dir_grid.addWidget(self.btn_north, 0, 1)
        dir_grid.addWidget(self.btn_west, 1, 0)
        dir_grid.addWidget(self.btn_east, 1, 2)
        dir_grid.addWidget(self.btn_south, 2, 1)
        dpad_layout.addLayout(dir_grid, stretch=3)

        alt_vbox = QVBoxLayout()
        alt_vbox.setSpacing(6)
        self.btn_alt_up = QPushButton()
        self.btn_alt_up.setMinimumHeight(48)
        self.btn_alt_up.setStyleSheet(dpad_btn_style)
        self.btn_alt_up.clicked.connect(
            lambda: self.on_nudge_direction_cm(d_alt_cm=float(self.step_alt_cm_input.value()))
        )

        self.btn_alt_down = QPushButton()
        self.btn_alt_down.setMinimumHeight(48)
        self.btn_alt_down.setStyleSheet(dpad_btn_style)
        self.btn_alt_down.clicked.connect(
            lambda: self.on_nudge_direction_cm(d_alt_cm=-float(self.step_alt_cm_input.value()))
        )

        alt_vbox.addWidget(self.btn_alt_up)
        alt_vbox.addWidget(self.btn_alt_down)
        dpad_layout.addLayout(alt_vbox, stretch=1)

        self._update_dpad_button_labels()
        vbox.addWidget(dpad_box)

        # Hàng 5: Lập & gửi hành trình nhiều điểm (CMD_WAYPOINT 0x15)
        mission_box = QGroupBox("Hành Trình Nhiều Điểm (CMD_WAYPOINT 0x15)")
        mission_row = QHBoxLayout(mission_box)
        mission_row.setSpacing(6)

        self.plan_mission_btn = QPushButton("Lập hành trình (0/50)")
        self.plan_mission_btn.setCheckable(True)
        self.plan_mission_btn.setToolTip(
            "Bật để click chọn lần lượt nhiều điểm trên Radar (tối đa 50 điểm)"
        )
        self.plan_mission_btn.setStyleSheet(
            "QPushButton:checked { background-color: #0284c7; border-color: #7dd3fc; color: white; }"
        )
        self.plan_mission_btn.toggled.connect(self._on_plan_mission_toggled)
        mission_row.addWidget(self.plan_mission_btn, stretch=2)

        self.undo_wp_btn = QPushButton("Xóa 1 điểm")
        self.undo_wp_btn.clicked.connect(self.on_undo_waypoint_clicked)
        mission_row.addWidget(self.undo_wp_btn)

        self.clear_wp_btn = QPushButton("Xóa hết")
        self.clear_wp_btn.clicked.connect(self.on_clear_waypoints_clicked)
        mission_row.addWidget(self.clear_wp_btn)

        self.send_mission_btn = QPushButton("Gửi hành trình")
        self.send_mission_btn.setStyleSheet(
            "QPushButton:enabled { background-color: #0369a1; border-color: #38bdf8; color: white; }"
        )
        self.send_mission_btn.clicked.connect(self.on_send_mission_clicked)
        mission_row.addWidget(self.send_mission_btn, stretch=1)

        vbox.addWidget(mission_box)

        return group

    def _update_dpad_button_labels(self) -> None:
        xy_cm = self.step_xy_cm_input.value()
        alt_cm = self.step_alt_cm_input.value()
        self.btn_north.setText(f"▲ TIẾN\n(+{xy_cm} cm)")
        self.btn_south.setText(f"▼ LÙI\n(-{xy_cm} cm)")
        self.btn_west.setText(f"◄ TRÁI\n(-{xy_cm} cm)")
        self.btn_east.setText(f"► PHẢI\n(+{xy_cm} cm)")
        self.btn_alt_up.setText(f"▲ BAY LÊN\n(+{alt_cm} cm)")
        self.btn_alt_down.setText(f"▼ HẠ THẤP\n(-{alt_cm} cm)")

    def _build_radar_and_log_panel(self) -> QGroupBox:
        group = QGroupBox("RADAR ƯỚC TÍNH VỊ TRÍ UAV (CM) & NHẬT KÝ SỰ KIỆN / ACK")
        vbox = QVBoxLayout(group)
        vbox.setSpacing(6)

        self.map_widget = MapPanelWidget()
        self.map_widget.coordinate_selected.connect(self._on_map_coordinate_clicked)
        vbox.addWidget(self.map_widget, stretch=4)

        self.log_view = QPlainTextEdit()
        self.log_view.setReadOnly(True)
        self.log_view.setMaximumHeight(145)
        vbox.addWidget(self.log_view, stretch=1)

        return group

    # ==================================================================
    # Quản lý trạng thái & Cập nhật Telemetry v1
    # ==================================================================
    def append_log(self, text: str) -> None:
        now = datetime.now().strftime("%H:%M:%S")
        self.log_view.appendPlainText(f"[{now}] {text}")

    def _set_controls_enabled(self, authenticated: bool) -> None:
        self.is_authenticated = authenticated
        for btn in (
            self.arm_btn,
            self.takeoff_btn,
            self.land_btn,
            self.rtl_btn,
            self.mode_auto_btn,
            self.mode_hold_btn,
            self.mode_manual_btn,
            self.get_status_btn,
            self.get_history_btn,
            self.btn_north,
            self.btn_south,
            self.btn_west,
            self.btn_east,
            self.btn_alt_up,
            self.btn_alt_down,
        ):
            btn.setEnabled(authenticated)
        self._refresh_mission_controls()

    def _update_battery_style(self, percent: int, battery_mv: int, low_flag: bool) -> None:
        self.battery_bar.setValue(percent)
        volts = battery_mv / 1000.0
        if low_flag or percent < 20:
            self.battery_bar.setFormat(f"{percent}% ({volts:.2f}V - PIN YẾU!)")
            self.battery_bar.setStyleSheet(
                "QProgressBar::chunk { background-color: #dc2626; border-radius: 3px; }"
            )
        else:
            self.battery_bar.setFormat(f"{percent}% ({volts:.2f}V / {battery_mv}mV)")
            self.battery_bar.setStyleSheet(
                "QProgressBar::chunk { background-color: #16a34a; border-radius: 3px; }"
            )

    def update_telemetry_ui(self, t: TelemetryPayload) -> None:
        """Cập nhật toàn bộ giao diện khi nhận gói TCP TELEMETRY_PUSH (0x21)."""
        self.current_lat_e7 = t.lat_e7
        self.current_lon_e7 = t.lon_e7
        if t.alt_cm > 0:
            self.current_alt_cm = t.alt_cm
        self.is_uav_armed = t.is_armed

        local_pos = t.has_local_position
        if local_pos:
            if not self._local_pos_active:
                self.map_widget.canvas_map.reset_home(0, 0)
                self._local_pos_active = True
            map_lat_e7, map_lon_e7 = cm_to_e7(t.x_cm, t.y_cm, 0, 0)
        else:
            if self._local_pos_active:
                self.map_widget.canvas_map.reset_home(0, 0)
                self._local_pos_active = False
            map_lat_e7, map_lon_e7 = t.lat_e7, t.lon_e7

        # Cập nhật vị trí trên Radar trước (để tự chốt HOME nếu là mẫu đầu tiên)
        self.map_widget.update_uav_position(
            lat_e7=map_lat_e7,
            lon_e7=map_lon_e7,
            flight_mode=t.flight_mode,
            alt_cm=t.alt_cm,
            flags=t.flags,
        )

        if local_pos:
            dx_cm, dy_cm = float(t.x_cm), float(t.y_cm)
        else:
            dx_cm, dy_cm = e7_to_cm(
                t.lat_e7,
                t.lon_e7,
                self.map_widget.home_lat_e7,
                self.map_widget.home_lon_e7,
            )

        # Động học
        self.alt_label.setText(f"{t.alt_cm} cm ({t.alt_m:.2f}m)")
        self.speed_label.setText(f"{t.ground_speed_cm_s} cm/s")
        self.yaw_label.setText(f"{t.yaw_deg:.1f}° / {t.heading_deg:.1f}°")
        self.roll_label.setText(f"{t.roll_deg:.1f}°")
        self.pitch_label.setText(f"{t.pitch_deg:.1f}°")
        self.pos_est_label.setText(f"X:{dx_cm:+.0f}cm | Y:{dy_cm:+.0f}cm")

        # Huy hiệu cờ trạng thái & tín hiệu
        if t.is_armed:
            self.arm_badge.setText("ARMED")
            self.arm_badge.setStyleSheet(
                "font-family: 'Consolas', monospace; font-size: 12px; font-weight: bold; "
                "padding: 3px 8px; border-radius: 4px; background-color: #14532d; color: #86efac;"
            )
            self.arm_btn.setText("DISARM\n(Tắt ĐC)")
        else:
            self.arm_badge.setText("DISARMED")
            self.arm_badge.setStyleSheet(
                "font-family: 'Consolas', monospace; font-size: 12px; font-weight: bold; "
                "padding: 3px 8px; border-radius: 4px; background-color: #1e293b; color: #94a3b8;"
            )
            self.arm_btn.setText("ARM\n(Bật ĐC)")

        if t.has_local_position:
            self.gps_badge.setText("LOCAL POS")
            self.gps_badge.setStyleSheet(
                "font-family: 'Consolas', monospace; font-size: 12px; font-weight: bold; "
                "padding: 3px 8px; border-radius: 4px; background-color: #14532d; color: #86efac;"
            )
        elif t.has_gps_fix:
            self.gps_badge.setText("GPS FIX")
            self.gps_badge.setStyleSheet(
                "font-family: 'Consolas', monospace; font-size: 12px; font-weight: bold; "
                "padding: 3px 8px; border-radius: 4px; background-color: #0c4a6e; color: #7dd3fc;"
            )
        else:
            self.gps_badge.setText("NO GPS")
            self.gps_badge.setStyleSheet(
                "font-family: 'Consolas', monospace; font-size: 12px; font-weight: bold; "
                "padding: 3px 8px; border-radius: 4px; background-color: #7f1d1d; color: #fecaca;"
            )

        self.sats_label.setText(f"Sats: {t.satellites}")
        self.rssi_label.setText(f"RSSI: {t.rssi} dBm")

        # Pin
        self._update_battery_style(t.battery_percent, t.battery_mv, t.is_low_battery)

        # Chế độ bay & cảnh báo Safe RTL
        try:
            mode_text = FlightMode(t.flight_mode).label_vi()
        except ValueError:
            mode_text = f"{t.flight_mode}: UNKNOWN"

        if t.is_rtl_active or t.flight_mode == int(FlightMode.RTL):
            self.flight_mode_label.setText("UAV ĐANG TỰ ĐỘNG BAY VỀ (SAFE RTL)")
            self.flight_mode_label.setStyleSheet(
                "padding: 7px; border-radius: 5px; background-color: #854d0e; color: #fef08a; font-weight: bold;"
            )
        else:
            self.flight_mode_label.setText(mode_text)
            self.flight_mode_label.setStyleSheet(
                "padding: 7px; border-radius: 5px; background-color: #1e293b; color: #38bdf8; font-weight: bold;"
            )

    def _on_telemetry_timeout(self, timed_out: bool) -> None:
        if timed_out and self.is_authenticated:
            self.flight_mode_label.setText("Mất tín hiệu Telemetry (> 3s)")
            self.flight_mode_label.setStyleSheet(
                "padding: 7px; border-radius: 5px; background-color: #991b1b; color: #fecaca; font-weight: bold;"
            )
            self.append_log("[CẢNH BÁO] Quá 3 giây chưa nhận được TELEMETRY_PUSH (0x21)!")

    def _on_cmd_ack_received(self, ack: CmdAckPayload) -> None:
        try:
            cmd_name = OpCode(ack.cmd_type).name
        except ValueError:
            cmd_name = f"0x{ack.cmd_type:02X}"
        try:
            status_text = ErrorCode(ack.status).label_vi()
        except ValueError:
            status_text = f"ERR({ack.status})"
        self.append_log(f"[RX <- ACK] {cmd_name} (seq={ack.cmd_seq}) -> {status_text}")

    def _on_status_received(self, st: StatusResPayload) -> None:
        if st.status == ErrorCode.OK:
            self.update_telemetry_ui(st.telemetry)
            self.append_log(f"[RX <- STATUS_RES] OK | mode={st.mode} | alt={st.telemetry.alt_cm}cm")
        else:
            try:
                err_name = ErrorCode(st.status).label_vi()
            except ValueError:
                err_name = f"ERR({st.status})"
            self.append_log(f"[RX <- STATUS_RES] {err_name}")

    def _on_history_received(self, status: int, samples: List[TelemetryPayload]) -> None:
        self.last_history = list(samples)
        if status != ErrorCode.OK:
            self.append_log(f"[RX <- HISTORY_RES] Lỗi truy vấn lịch sử: status={status}")
            return
        if not samples:
            self.append_log("[RX <- HISTORY_RES] Không có mẫu lịch sử nào trong khoảng thời gian yêu cầu.")
            return
        first, last = samples[0], samples[-1]
        self.append_log(
            f"[RX <- HISTORY_RES] Nhận {len(samples)} mẫu | "
            f"Đầu: alt={first.alt_cm}cm, gs={first.ground_speed_cm_s}cm/s | "
            f"Cuối: alt={last.alt_cm}cm, gs={last.ground_speed_cm_s}cm/s"
        )

    def _on_event_received(self, ev: EventPayload) -> None:
        try:
            ev_name = EventCode(ev.event_code).label_vi()
        except ValueError:
            ev_name = f"EVENT({ev.event_code})"
        self.append_log(f"[EVENT] {ev_name}: {ev.message}")

        if ev.event_code in (EventCode.UAV_OFFLINE, EventCode.TELEMETRY_STALE):
            self.flight_mode_label.setText(f"CẢNH BÁO: {ev.message}")
            self.flight_mode_label.setStyleSheet(
                "padding: 7px; border-radius: 5px; background-color: #991b1b; color: #fecaca; font-weight: bold;"
            )
        elif ev.event_code == EventCode.RTL_ACTIVE:
            self.flight_mode_label.setText("UAV ĐANG TỰ ĐỘNG BAY VỀ (SAFE RTL)")
            self.flight_mode_label.setStyleSheet(
                "padding: 7px; border-radius: 5px; background-color: #854d0e; color: #fef08a; font-weight: bold;"
            )

    def _on_error_received(self, err: ErrorPayload) -> None:
        try:
            err_name = ErrorCode(err.status).label_vi()
        except ValueError:
            err_name = f"ERR({err.status})"
        self.append_log(f"[ERROR] {err_name} | {err.message}")

    # ==================================================================
    # Điều khiển Bay v1 (ARM, TAKEOFF, LAND, RTL, SET_MODE, GOTO, WAYPOINT)
    # ==================================================================
    def on_arm_clicked(self) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            self.tcp_worker.send_arm()

    def on_takeoff_clicked(self) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            self.target_alt_cm = max(10, self.current_alt_cm)
            self.tcp_worker.send_takeoff()

    def on_land_clicked(self) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            self.map_widget.set_target_point(None)
            self.map_widget.set_waypoints([])
            self.waypoints.clear()
            self._refresh_mission_controls()
            self.tcp_worker.send_land()

    def on_rtl_clicked(self) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            self.map_widget.set_target_point(None)
            self.map_widget.set_waypoints([])
            self.waypoints.clear()
            self._refresh_mission_controls()
            self.tcp_worker.send_rtl()

    def on_set_mode_clicked(self, mode: SetModeValue) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            self.tcp_worker.send_set_mode(int(mode))

    def on_get_status_clicked(self) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            self.tcp_worker.send_get_status()

    def on_get_history_clicked(self) -> None:
        if self.is_authenticated and self.tcp_worker is not None:
            now_ms = int(time.time() * 1000)
            self.tcp_worker.send_get_history(from_ms=0, to_ms=now_ms + 86_400_000, max_samples=50)

    def on_nudge_direction_cm(
        self,
        dx_east_cm: float = 0.0,
        dy_north_cm: float = 0.0,
        d_alt_cm: float = 0.0,
    ) -> None:
        """
        Điều hướng theo bước cm -> tính tọa độ đích (lat_e7, lon_e7, alt_cm)
        và gửi gói `CMD_GOTO (0x13)` chuẩn v1.
        """
        if not self.is_authenticated or self.tcp_worker is None:
            return

        if self.map_widget.canvas_map.target_point is not None:
            base_lat_e7, base_lon_e7 = self.map_widget.canvas_map.target_point
        else:
            base_lat_e7, base_lon_e7 = self.current_lat_e7, self.current_lon_e7

        target_lat_e7, target_lon_e7 = cm_to_e7(
            dx_east_cm=dx_east_cm,
            dy_north_cm=dy_north_cm,
            home_lat_e7=base_lat_e7,
            home_lon_e7=base_lon_e7,
        )
        if d_alt_cm != 0:
            self.target_alt_cm = max(1, min(1_000_000, int(round(self.target_alt_cm + d_alt_cm))))
        target_alt_cm = max(1, self.target_alt_cm)

        self.map_widget.set_waypoints([])
        self.map_widget.set_target_point((target_lat_e7, target_lon_e7))
        self.tcp_worker.send_goto(target_lat_e7, target_lon_e7, target_alt_cm)

    def _refresh_mission_controls(self) -> None:
        count = len(self.waypoints)
        if self.plan_mission_btn.isChecked():
            self.plan_mission_btn.setText(f"Đang chọn trên Radar ({count}/{MAX_WAYPOINTS})")
        else:
            self.plan_mission_btn.setText(f"Lập hành trình ({count}/{MAX_WAYPOINTS})")
        self.undo_wp_btn.setEnabled(count > 0)
        self.clear_wp_btn.setEnabled(count > 0)
        self.send_mission_btn.setEnabled(self.is_authenticated and count > 0)

    def _on_plan_mission_toggled(self, checked: bool) -> None:
        self._refresh_mission_controls()
        if checked:
            self.map_widget.set_target_point(None)
            self.append_log("[Hành trình] Đã bật chế độ chọn điểm: click lên Radar để thêm Waypoint.")

    def on_undo_waypoint_clicked(self) -> None:
        if self.waypoints:
            self.waypoints.pop()
            self.map_widget.set_waypoints(self.waypoints)
            self._refresh_mission_controls()
            self.append_log(f"[Hành trình] Đã xóa điểm cuối (còn {len(self.waypoints)} điểm).")

    def on_clear_waypoints_clicked(self) -> None:
        self.waypoints.clear()
        self.map_widget.set_waypoints([])
        self._refresh_mission_controls()
        self.append_log("[Hành trình] Đã xóa toàn bộ danh sách điểm.")

    def on_send_mission_clicked(self) -> None:
        if not self.is_authenticated or self.tcp_worker is None or not self.waypoints:
            return
        if self.plan_mission_btn.isChecked():
            self.plan_mission_btn.setChecked(False)
        self.send_mission_waypoints(self.waypoints)

    def _on_map_coordinate_clicked(self, lat_e7: int, lon_e7: int) -> None:
        dx_cm, dy_cm = e7_to_cm(
            lat_e7, lon_e7, self.map_widget.home_lat_e7, self.map_widget.home_lon_e7
        )
        if self.plan_mission_btn.isChecked():
            if len(self.waypoints) >= MAX_WAYPOINTS:
                QMessageBox.warning(
                    self,
                    "Giới hạn hành trình",
                    f"Tối đa {MAX_WAYPOINTS} điểm Waypoint trong 1 lần gửi!",
                )
                return
            alt_cm = max(10, self.target_alt_cm)
            wp = WaypointItem(
                lat_e7=lat_e7,
                lon_e7=lon_e7,
                alt_cm=alt_cm,
                hold_ms=0,
                action=0,
                radius_cm=2,
            )
            self.waypoints.append(wp)
            self.map_widget.set_waypoints(self.waypoints)
            self._refresh_mission_controls()
            self.append_log(
                f"[Hành trình] +WP#{len(self.waypoints)}: X={dx_cm:+.0f}cm, Y={dy_cm:+.0f}cm, Alt={alt_cm}cm"
            )
            return

        self.append_log(f"[Radar] Chọn điểm đích CMD_GOTO: X={dx_cm:+.0f}cm, Y={dy_cm:+.0f}cm")
        if self.is_authenticated and self.tcp_worker is not None:
            alt_cm = max(10, self.target_alt_cm)
            self.map_widget.set_waypoints([])
            self.map_widget.set_target_point((lat_e7, lon_e7))
            self.tcp_worker.send_goto(lat_e7, lon_e7, alt_cm)

    def send_mission_waypoints(self, waypoints: List[WaypointItem]) -> None:
        """Gửi danh sách hành trình `CMD_WAYPOINT (0x15)` (1..50 điểm)."""
        if not self.is_authenticated or self.tcp_worker is None:
            return
        if not (1 <= len(waypoints) <= MAX_WAYPOINTS):
            return
        self.waypoints = list(waypoints)
        self.map_widget.set_target_point(None)
        self.map_widget.set_waypoints(self.waypoints)
        self._refresh_mission_controls()
        self.tcp_worker.send_waypoints(self.waypoints)

    # ==================================================================
    # Kết nối & Ngắt kết nối TCP v1
    # ==================================================================
    def on_connect_clicked(self) -> None:
        if self.tcp_worker is not None and self.tcp_worker.isRunning():
            return

        server_ip = self.ip_input.text().strip()
        tcp_port = self.tcp_port_input.value()
        device_id = self.device_id_input.text().strip()
        password = self.secret_key_input.text()
        salt_hex = self.salt_hex

        if not server_ip or not device_id:
            QMessageBox.warning(self, "Thiếu thông tin", "Vui lòng nhập Server IP và User ID!")
            return

        self.connect_btn.setEnabled(False)
        self.disconnect_btn.setEnabled(True)
        self.conn_status_label.setText("CONNECTING...")
        self.conn_status_label.setStyleSheet(
            "font-weight: bold; color: #38bdf8; padding: 4px 10px; "
            "background-color: #1e293b; border-radius: 4px;"
        )

        self.map_widget.canvas_map.reset_home(0, 0)
        self._local_pos_active = False
        self.map_widget.set_target_point(None)

        self.tcp_worker = TcpClientWorker(
            server_ip=server_ip,
            tcp_port=tcp_port,
            device_id=device_id,
            password=password,
            salt_hex=salt_hex,
            uav_id=1,
            rate_hz=0,
            parent=self,
        )
        self.tcp_worker.auth_result.connect(self._on_auth_result)
        self.tcp_worker.connection_closed.connect(self._on_connection_closed)
        self.tcp_worker.telemetry_received.connect(self.update_telemetry_ui)
        self.tcp_worker.telemetry_timeout.connect(self._on_telemetry_timeout)
        self.tcp_worker.cmd_ack_received.connect(self._on_cmd_ack_received)
        self.tcp_worker.status_received.connect(self._on_status_received)
        self.tcp_worker.history_received.connect(self._on_history_received)
        self.tcp_worker.event_received.connect(self._on_event_received)
        self.tcp_worker.error_received.connect(self._on_error_received)
        self.tcp_worker.command_sent.connect(self.append_log)
        self.tcp_worker.log_message.connect(self.append_log)
        self.tcp_worker.start()

    def on_disconnect_clicked(self) -> None:
        if self.tcp_worker is not None:
            self.tcp_worker.stop_worker()
            self.tcp_worker.wait(1500)
            self.tcp_worker = None

        self._set_controls_enabled(False)
        self.connect_btn.setEnabled(True)
        self.disconnect_btn.setEnabled(False)
        self.conn_status_label.setText("DISCONNECTED")
        self.conn_status_label.setStyleSheet(
            "font-weight: bold; color: #f87171; padding: 4px 10px; "
            "background-color: #1e293b; border-radius: 4px;"
        )
        self.append_log("[Hệ thống] Đã ngắt kết nối.")

    def _on_auth_result(self, success: bool, message: str, token_hex: str) -> None:
        if success:
            self.session_token = token_hex
            self._set_controls_enabled(True)
            short_tok = token_hex[:12] + "..." if len(token_hex) > 12 else token_hex
            self.conn_status_label.setText(f"CONNECTED ({short_tok})")
            self.conn_status_label.setStyleSheet(
                "font-weight: bold; color: #4ade80; padding: 4px 10px; "
                "background-color: #1e293b; border-radius: 4px;"
            )
            self.append_log(f"[Xác thực OK] {message} | token={short_tok}")
        else:
            self._set_controls_enabled(False)
            self.connect_btn.setEnabled(True)
            self.disconnect_btn.setEnabled(False)
            self.conn_status_label.setText(f"AUTH FAILED ({message})")
            self.conn_status_label.setStyleSheet(
                "font-weight: bold; color: #f87171; padding: 4px 10px; "
                "background-color: #1e293b; border-radius: 4px;"
            )
            self.append_log(f"[Lỗi xác thực] {message}")

    def _on_connection_closed(self, reason: str) -> None:
        self._set_controls_enabled(False)
        self.connect_btn.setEnabled(True)
        self.disconnect_btn.setEnabled(False)
        self.conn_status_label.setText("DISCONNECTED")
        self.conn_status_label.setStyleSheet(
            "font-weight: bold; color: #f87171; padding: 4px 10px; "
            "background-color: #1e293b; border-radius: 4px;"
        )
        self.append_log(f"[Mất kết nối TCP] {reason}")

    def closeEvent(self, event) -> None:
        self.on_disconnect_clicked()
        super().closeEvent(event)
