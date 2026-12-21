#include "hardware_network.h"
#include "uav_link.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "flight_control.h"
#include <math.h>
#include <string.h>
#include <sys/time.h>

static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static drone_setpoint_t *target;
static uav_state_t measured;
static bool linked, landing, landed;
static uint32_t land_started;
static float land_height;
enum { CALIB_IDLE, CALIB_RUNNING, CALIB_DONE };
static int calibration_state;
static uint16_t calibration_status;
static uint32_t now_ms(void) { return esp_timer_get_time() / 1000ULL; }

static void begin_landing_locked(float height) {
    if (!target || !target->armed || landing)
        return;
    land_started = now_ms();
    land_height = fmaxf(height, 0.05f);
    target->z_target = land_height;
    target->vx_target = target->vy_target = target->yaw_rate_target = 0;
    if (measured.is_initialized) {
        /* flight_control dùng +x_target = tiến; EKF x ngược dấu (+ = phía sau). */
        target->x_target = -measured.x;
        target->y_target = measured.y;
        target->pos_target_valid = true;
    }
    landing = true;
    landed = false;
}

static void failsafe_land_locked(void) {
    if (target && target->armed && !landing)
        begin_landing_locked(measured.is_initialized ? measured.z : target->z_target);
}

static void calibration_worker(void *arg) {
    (void)arg;
    esp_err_t result = state_estimator_calibrate_gyro();
    portENTER_CRITICAL(&guard);
    calibration_status = result == ESP_OK ? 0 : 13;
    calibration_state = CALIB_DONE;
    portEXIT_CRITICAL(&guard);
    vTaskDelete(NULL);
}

bool uav_calibration_result(uint16_t *status) {
    portENTER_CRITICAL(&guard);
    bool ready = calibration_state == CALIB_DONE;
    if (ready) {
        *status = calibration_status;
        calibration_state = CALIB_IDLE;
    }
    portEXIT_CRITICAL(&guard);
    return ready;
}

void hardware_network_start(drone_setpoint_t *setpoint) {
    target = setpoint;
    uav_link_start();
}

void uav_link_alive(bool alive) {
    portENTER_CRITICAL(&guard);
    linked = alive;
    if (alive) target->last_packet_ms = now_ms();
    else failsafe_land_locked();
    portEXIT_CRITICAL(&guard);
}

void uav_link_weak_heartbeat(void) {
    portENTER_CRITICAL(&guard);
    failsafe_land_locked();
    portEXIT_CRITICAL(&guard);
}

void uav_link_connected(void) {
    bool reset = false;
    portENTER_CRITICAL(&guard);
    /* Only reset a grounded, disarmed UAV; never disturb an armed flight. */
    if (target && !target->armed && calibration_state == CALIB_IDLE) {
        target->z_target = 0;
        target->vx_target = target->vy_target = target->yaw_rate_target = 0;
        target->motor_test_active = false;
        target->pos_target_valid = false;
        landing = false;
        landed = false;
        reset = true;
    }
    portEXIT_CRITICAL(&guard);
    if (reset) state_estimator_request_reset();
}

uint16_t uav_command(uint8_t type, const uint8_t *p, uint32_t n) {
    if (type == 0x18) {
        portENTER_CRITICAL(&guard);
        uint16_t status = n ? 7 :
            !linked || !measured.is_initialized || target->armed ||
            calibration_state != CALIB_IDLE ? 12 : 0;
        if (!status) calibration_state = CALIB_RUNNING;
        portEXIT_CRITICAL(&guard);
        if (status) return status;
        if (xTaskCreate(calibration_worker, "gyro_calib", 4096, NULL, 3, NULL) != pdPASS) {
            portENTER_CRITICAL(&guard);
            calibration_state = CALIB_IDLE;
            portEXIT_CRITICAL(&guard);
            return 13;
        }
        uav_status_led_blink(3);
        return UAV_COMMAND_PENDING;
    }
    uint16_t status = 0;
    portENTER_CRITICAL(&guard);
    if (!linked || !measured.is_initialized || calibration_state != CALIB_IDLE) status = 12;
    else if ((type == 0x10 || type == 0x11 || type == 0x12 || type == 0x14) && n)
        status = 7;
    else if (type == 0x14) {
        if (target->armed) {
            /* Match the hardware client's explicit DISARM, including in flight. */
            target->armed = false;
            target->z_target = 0;
            target->vx_target = target->vy_target = target->yaw_rate_target = 0;
            target->motor_test_active = false;
            landing = false;
        }
        else if (landing || measured.z > 0.08f || target->z_target > 0.01f) status = 12;
        else {
            target->armed = true;
            target->z_target = 0;
            target->vx_target = target->vy_target = target->yaw_rate_target = 0;
            target->motor_test_active = false;
            target->pos_target_valid = false;
            landed = false;
        }
    } else if (type == 0x10) {
        if (!target->armed || landing || target->z_target > 0.01f) status = 12;
        else {
            target->z_target = CONFIG_UAV_TAKEOFF_CM / 100.0f;
            target->x_target = -measured.x;
            target->y_target = measured.y;
            target->pos_target_valid = true;
            landed = false;
        }
    } else if (type == 0x11) {
        if (target->armed) {
            if (!landing) begin_landing_locked(target->z_target);
            target->vx_target = target->vy_target = target->yaw_rate_target = 0;
        }
    } else if (type == 0x16) {
        if (n != 1 || p[0] > 2) status = 7;
        else if (p[0] != 1) status = 8;
        else if (landing) status = 12;
        else {
            target->vx_target = target->vy_target = target->yaw_rate_target = 0;
            target->x_target = -measured.x;
            target->y_target = measured.y;
            target->pos_target_valid = true;
        }
    } else status = 8; /* No GPS navigation/mission implementation in hardware. */
    portEXIT_CRITICAL(&guard);
    return status;
}

drone_setpoint_t hardware_network_snapshot(const uav_state_t *state) {
    portENTER_CRITICAL(&guard);
    measured = *state;
    /* Link loss while armed: land in place instead of cutting motors immediately. */
    if ((uint32_t)(now_ms() - target->last_packet_ms) > FAILSAFE_TIMEOUT_MS) {
        target->motor_test_active = false;
        if (target->armed) failsafe_land_locked();
        else target->z_target = 0;
    }
    if (landing) {
        /* Match drone_control.py: 30 x 100ms ramp to 5cm, wait 500ms, disarm. */
        uint32_t elapsed = now_ms() - land_started;
        if (land_height <= 0.05f || elapsed >= 3500) {
            target->armed = false;
            target->z_target = 0;
            landing = false;
            landed = true;
        } else {
            uint32_t step = elapsed / 100 + 1;
            if (step > 30) step = 30;
            target->z_target = fmaxf(0.05f, land_height * (1.0f - step / 30.0f));
        }
    }
    drone_setpoint_t copy = *target;
    portEXIT_CRITICAL(&guard);
    return copy;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static void put32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}
static int32_t scaled(float value, float scale, int32_t low, int32_t high) {
    if (!isfinite(value)) return 0;
    float v = value * scale;
    if (v < low) return low;
    if (v > high) return high;
    return (int32_t)lroundf(v);
}

void uav_telemetry(uint8_t p[52]) {
    portENTER_CRITICAL(&guard);
    uav_state_t s = measured;
    bool armed = target->armed, descending = landing, on_ground = landed;
    bool local_valid = s.is_initialized;
    portEXIT_CRITICAL(&guard);
    memset(p, 0, 52);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t stamp = (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    put32(p, stamp >> 32); put32(p + 4, stamp);
    put32(p + 16, scaled(s.z, 100, 0, 1000000));
    put16(p + 20, (uint16_t)scaled(s.roll_deg, 100, -32768, 32767));
    put16(p + 22, (uint16_t)scaled(s.pitch_deg, 100, -32768, 32767));
    float yaw = isfinite(s.yaw_deg) ? fmodf(s.yaw_deg, 360.0f) : 0;
    if (yaw < 0) yaw += 360;
    put16(p + 24, scaled(yaw, 100, 0, 35999));
    put16(p + 28, scaled(hypotf(s.vx, s.vy), 100, 0, 65535));
    put16(p + 30, (uint16_t)scaled(battery_read_voltage(), 1000, 0, 65535));
    p[32] = descending ? 4 : armed ? 2 : on_ground ? 6 : 0;
    p[33] = (armed ? 1 : 0) | (local_valid ? 0x10 : 0);
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) p[35] = (uint8_t)ap.rssi;
    /* Local optical-flow position: not GPS, GPS-fix flag stays clear. */
    /* Giữ quy ước người dùng +x = tiến, +y = phải như flight_control/sample. */
    put16(p + 46, (uint16_t)scaled(-s.x, 100, -32768, 32767));
    put16(p + 48, (uint16_t)scaled(s.y, 100, -32768, 32767));
}
