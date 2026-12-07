"""
Màn hình Radar Ước tính Vị trí UAV (2D Radar Position View - Giao thức v1 Fixed-Point).
Sử dụng tọa độ số nguyên 32-bit `lat_e7` / `lon_e7` (độ * 10^7, 1 đơn vị e7 ≈ 1.1132 cm)
khớp 100% với Server C v1 (`server/docs/PROTOCOL.md` & `server/web_gateway.py`):
- Không còn sai số làm tròn `float` 32-bit dù gốc HOME ở `(0, 0)` hay tọa độ GPS thực tế.
- Hiển thị các vòng tròn cự ly theo cm (mặc định 100 / 200 / 300 cm, tự mở rộng khi bay xa).
- Cho phép click trực tiếp lên Radar để gửi lệnh `CMD_GOTO (0x13)` tới điểm đó.
"""

from __future__ import annotations

import math
from typing import List, Optional, Tuple

from PyQt6.QtCore import QPointF, Qt, pyqtSignal
from PyQt6.QtGui import QBrush, QColor, QFont, QPainter, QPen
from PyQt6.QtWidgets import QVBoxLayout, QWidget

from protocol import FlightMode, TelemetryFlags, WaypointItem

# Tỷ lệ quy đổi chuẩn theo server/web_gateway.py: 1 độ ≈ 11,132,000 cm => 1 đơn vị e7 = 1.1132 cm
CM_PER_DEG_LAT: float = 11_132_000.0
CM_PER_E7_LAT: float = CM_PER_DEG_LAT / 1e7  # 1.1132 cm / e7


def _cos_lat_from_e7(home_lat_e7: int) -> float:
    return max(0.01, math.cos(math.radians(home_lat_e7 / 1e7)))


def e7_to_cm(
    lat_e7: int,
    lon_e7: int,
    home_lat_e7: int = 0,
    home_lon_e7: int = 0,
) -> Tuple[float, float]:
    """Đổi tọa độ fixed-point (lat_e7, lon_e7) sang khoảng cách cm (X Đông-Tây, Y Bắc-Nam) so với HOME."""
    cos_lat = _cos_lat_from_e7(home_lat_e7)
    dx_cm = (lon_e7 - home_lon_e7) * CM_PER_E7_LAT * cos_lat
    dy_cm = (lat_e7 - home_lat_e7) * CM_PER_E7_LAT
    return dx_cm, dy_cm


def cm_to_e7(
    dx_east_cm: float,
    dy_north_cm: float,
    home_lat_e7: int = 0,
    home_lon_e7: int = 0,
) -> Tuple[int, int]:
    """Đổi khoảng cách cm (X, Y) so với HOME sang tọa độ số nguyên (lat_e7, lon_e7)."""
    cos_lat = _cos_lat_from_e7(home_lat_e7)
    lat_e7 = home_lat_e7 + int(round(dy_north_cm / CM_PER_E7_LAT))
    lon_e7 = home_lon_e7 + int(round(dx_east_cm / (CM_PER_E7_LAT * cos_lat)))
    lat_e7 = max(-900_000_000, min(900_000_000, lat_e7))
    lon_e7 = max(-1_800_000_000, min(1_800_000_000, lon_e7))
    return lat_e7, lon_e7


class TacticalCanvasMap(QWidget):
    """Màn hình Radar 2D hiển thị vị trí UAV (đơn vị cm) so với Trạm gốc HOME."""

    coordinate_clicked = pyqtSignal(int, int)  # (lat_e7, lon_e7)

    def __init__(self, parent=None) -> None:
        super().__init__(parent)
        self.setMinimumSize(420, 360)
        self.setCursor(Qt.CursorShape.CrossCursor)

        self.home_lat_e7: int = 0
        self.home_lon_e7: int = 0
        self._home_locked: bool = False

        self.uav_lat_e7: int = 0
        self.uav_lon_e7: int = 0
        self.uav_alt_cm: int = 0
        self.uav_mode: int = int(FlightMode.DISARMED)
        self.uav_flags: int = 0

        # Bán kính hiển thị mặc định 15 cm (vòng 5 / 10 / 15 cm), tự mở rộng khi UAV bay xa hơn
        self.radar_range_cm: float = 15.0
        self.target_point: Optional[Tuple[int, int]] = None  # Điểm đích CMD_GOTO (lat_e7, lon_e7)
        self.waypoints: List[WaypointItem] = []
        self.trail: List[Tuple[int, int]] = [(0, 0)]

    def reset_home(self, home_lat_e7: int = 0, home_lon_e7: int = 0) -> None:
        self.home_lat_e7 = home_lat_e7
        self.home_lon_e7 = home_lon_e7
        self._home_locked = False
        self.trail = [(home_lat_e7, home_lon_e7)]
        self.update()

    def _cm_to_screen(self, dx_cm: float, dy_cm: float) -> QPointF:
        cx = self.width() / 2.0
        cy = self.height() / 2.0
        radius_px = min(self.width(), self.height()) * 0.40
        scale = radius_px / max(self.radar_range_cm, 5.0)
        return QPointF(cx + dx_cm * scale, cy - dy_cm * scale)

    def _e7_to_screen(self, lat_e7: int, lon_e7: int) -> QPointF:
        dx_cm, dy_cm = e7_to_cm(lat_e7, lon_e7, self.home_lat_e7, self.home_lon_e7)
        return self._cm_to_screen(dx_cm, dy_cm)

    def _screen_to_e7(self, sx: float, sy: float) -> Tuple[int, int]:
        cx = self.width() / 2.0
        cy = self.height() / 2.0
        radius_px = min(self.width(), self.height()) * 0.40
        scale = radius_px / max(self.radar_range_cm, 5.0)
        dx_cm = (sx - cx) / scale
        dy_cm = (cy - sy) / scale
        return cm_to_e7(dx_cm, dy_cm, self.home_lat_e7, self.home_lon_e7)

    def mousePressEvent(self, event) -> None:
        if event.button() == Qt.MouseButton.LeftButton:
            pos = event.position()
            lat_e7, lon_e7 = self._screen_to_e7(pos.x(), pos.y())
            self.coordinate_clicked.emit(lat_e7, lon_e7)

    def paintEvent(self, event) -> None:
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)

        painter.fillRect(self.rect(), QColor("#090d16"))

        cx = self.width() / 2.0
        cy = self.height() / 2.0
        radius_px = min(self.width(), self.height()) * 0.40

        uav_dx_cm, uav_dy_cm = e7_to_cm(
            self.uav_lat_e7, self.uav_lon_e7, self.home_lat_e7, self.home_lon_e7
        )
        max_dist_cm = math.hypot(uav_dx_cm, uav_dy_cm)

        if self.target_point is not None:
            tx, ty = e7_to_cm(
                self.target_point[0], self.target_point[1], self.home_lat_e7, self.home_lon_e7
            )
            max_dist_cm = max(max_dist_cm, math.hypot(tx, ty))
        for wp in self.waypoints:
            wx, wy = e7_to_cm(wp.lat_e7, wp.lon_e7, self.home_lat_e7, self.home_lon_e7)
            max_dist_cm = max(max_dist_cm, math.hypot(wx, wy))

        self.radar_range_cm = max(15.0, math.ceil((max_dist_cm + 3.0) / 15.0) * 15.0)

        # Vẽ 3 vòng tròn cự ly Radar
        ring_pen = QPen(QColor("#1e293b"), 1, Qt.PenStyle.SolidLine)
        painter.setPen(ring_pen)
        painter.setFont(QFont("Consolas", 8))
        for frac in (1.0 / 3.0, 2.0 / 3.0, 1.0):
            r = radius_px * frac
            painter.drawEllipse(QPointF(cx, cy), r, r)
            ring_dist_cm = int(round(self.radar_range_cm * frac))
            painter.setPen(QColor("#475569"))
            painter.drawText(QPointF(cx + 4, cy - r + 12), f"{ring_dist_cm} cm")
            painter.setPen(ring_pen)

        # Trục Bắc-Nam & Đông-Tây
        painter.drawLine(QPointF(cx - radius_px - 15, cy), QPointF(cx + radius_px + 15, cy))
        painter.drawLine(QPointF(cx, cy - radius_px - 15), QPointF(cx, cy + radius_px + 15))

        # Nhãn 4 hướng
        painter.setPen(QColor("#38bdf8"))
        painter.setFont(QFont("Segoe UI", 9, QFont.Weight.Bold))
        painter.drawText(QPointF(cx - 28, cy - radius_px - 20), "TIẾN (Bắc)")
        painter.drawText(QPointF(cx - 26, cy + radius_px + 30), "LÙI (Nam)")
        painter.drawText(QPointF(cx + radius_px + 20, cy + 4), "PHẢI (Đông)")
        painter.drawText(QPointF(cx - radius_px - 75, cy + 4), "TRÁI (Tây)")

        # Vẽ Trạm gốc HOME [H]
        painter.setPen(QPen(QColor("#94a3b8"), 2))
        painter.setBrush(QBrush(QColor("#334155")))
        painter.drawRect(int(cx - 6), int(cy - 6), 12, 12)
        painter.setPen(QColor("#cbd5e1"))
        painter.setFont(QFont("Consolas", 8, QFont.Weight.Bold))
        painter.drawText(QPointF(cx + 10, cy + 14), "HOME (0, 0)")

        # Vẽ vệt di chuyển thực tế của UAV (Trail)
        if len(self.trail) > 1:
            painter.setPen(QPen(QColor("#16a34a"), 2))
            for i in range(len(self.trail) - 1):
                p1 = self._e7_to_screen(self.trail[i][0], self.trail[i][1])
                p2 = self._e7_to_screen(self.trail[i + 1][0], self.trail[i + 1][1])
                painter.drawLine(p1, p2)

        uav_pt = self._e7_to_screen(self.uav_lat_e7, self.uav_lon_e7)

        # Vẽ điểm đích CMD_GOTO (nếu UAV chưa tới nơi)
        if self.target_point is not None:
            t_lat_e7, t_lon_e7 = self.target_point
            tx_cm, ty_cm = e7_to_cm(t_lat_e7, t_lon_e7, self.home_lat_e7, self.home_lon_e7)
            if math.hypot(tx_cm - uav_dx_cm, ty_cm - uav_dy_cm) > 0.6:
                t_pt = self._e7_to_screen(t_lat_e7, t_lon_e7)
                painter.setPen(QPen(QColor("#38bdf8"), 2, Qt.PenStyle.DashLine))
                painter.drawLine(uav_pt, t_pt)
                painter.setPen(QPen(QColor("#e0f2fe"), 2))
                painter.setBrush(QBrush(QColor("#0284c7")))
                painter.drawEllipse(t_pt, 5, 5)
                painter.setPen(QColor("#38bdf8"))
                painter.drawText(QPointF(t_pt.x() + 9, t_pt.y() - 8), f"Đích ({tx_cm:+.0f}cm, {ty_cm:+.0f}cm)")

        # Vẽ danh sách Waypoints (nếu có)
        if self.waypoints:
            first_pt = self._e7_to_screen(self.waypoints[0].lat_e7, self.waypoints[0].lon_e7)
            painter.setPen(QPen(QColor("#38bdf8"), 2, Qt.PenStyle.DashLine))
            painter.drawLine(uav_pt, first_pt)
            for i in range(len(self.waypoints) - 1):
                p1 = self._e7_to_screen(self.waypoints[i].lat_e7, self.waypoints[i].lon_e7)
                p2 = self._e7_to_screen(self.waypoints[i + 1].lat_e7, self.waypoints[i + 1].lon_e7)
                painter.drawLine(p1, p2)
            for idx, wp in enumerate(self.waypoints):
                pt = self._e7_to_screen(wp.lat_e7, wp.lon_e7)
                painter.setPen(QPen(QColor("#e0f2fe"), 2))
                painter.setBrush(QBrush(QColor("#0284c7")))
                painter.drawEllipse(pt, 5, 5)
                painter.setPen(QColor("#38bdf8"))
                painter.drawText(QPointF(pt.x() + 9, pt.y() - 8), f"WP#{idx + 1}")

        # Vẽ chấm tròn UAV đồng tâm (vàng khi RTL_ACTIVE hoặc mode == RTL)
        is_rtl = bool(self.uav_flags & TelemetryFlags.RTL_ACTIVE) or self.uav_mode == int(FlightMode.RTL)
        uav_color = QColor("#eab308") if is_rtl else QColor("#22c55e")
        painter.setPen(QPen(QColor("#ffffff"), 2))
        painter.setBrush(QBrush(uav_color))
        painter.drawEllipse(uav_pt, 7, 7)

        painter.setPen(uav_color)
        painter.setFont(QFont("Consolas", 9, QFont.Weight.Bold))
        painter.drawText(
            QPointF(uav_pt.x() + 12, uav_pt.y() + 5),
            f"UAV ({uav_dx_cm:+.0f}cm, {uav_dy_cm:+.0f}cm | Cao {self.uav_alt_cm}cm)",
        )


class MapPanelWidget(QWidget):
    """Khung chứa Màn hình Radar Ước tính Vị trí UAV."""

    coordinate_selected = pyqtSignal(int, int)  # (lat_e7, lon_e7)

    def __init__(self, parent=None) -> None:
        super().__init__(parent)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        self.canvas_map = TacticalCanvasMap()
        self.canvas_map.coordinate_clicked.connect(self.coordinate_selected.emit)
        layout.addWidget(self.canvas_map)

    @property
    def home_lat_e7(self) -> int:
        return self.canvas_map.home_lat_e7

    @property
    def home_lon_e7(self) -> int:
        return self.canvas_map.home_lon_e7

    def set_target_point(self, target: Optional[Tuple[int, int]]) -> None:
        self.canvas_map.target_point = target
        self.canvas_map.update()

    def set_waypoints(self, waypoints: List[WaypointItem]) -> None:
        self.canvas_map.waypoints = list(waypoints)
        self.canvas_map.update()

    def update_uav_position(
        self,
        lat_e7: int,
        lon_e7: int,
        flight_mode: int = 0,
        alt_cm: int = 0,
        flags: int = 0,
    ) -> None:
        # Tự động chốt gốc HOME nếu nhận được mẫu GPS đầu tiên tại tọa độ thực tế ngoài (0, 0)
        if not self.canvas_map._home_locked:
            if (flags & TelemetryFlags.GPS_FIX) and (lat_e7 != 0 or lon_e7 != 0):
                self.canvas_map.home_lat_e7 = lat_e7
                self.canvas_map.home_lon_e7 = lon_e7
                self.canvas_map.trail = [(lat_e7, lon_e7)]
            self.canvas_map._home_locked = True

        self.canvas_map.uav_lat_e7 = lat_e7
        self.canvas_map.uav_lon_e7 = lon_e7
        self.canvas_map.uav_mode = flight_mode
        self.canvas_map.uav_alt_cm = alt_cm
        self.canvas_map.uav_flags = flags
        if not self.canvas_map.trail or self.canvas_map.trail[-1] != (lat_e7, lon_e7):
            self.canvas_map.trail.append((lat_e7, lon_e7))
            if len(self.canvas_map.trail) > 400:
                self.canvas_map.trail.pop(0)
        self.canvas_map.update()

    def clear_trail(self) -> None:
        self.canvas_map.trail = [(self.canvas_map.uav_lat_e7, self.canvas_map.uav_lon_e7)]
        self.canvas_map.update()
