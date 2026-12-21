#include <assert.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <sys/time.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "state_estimator.h"
#include "uav_link.h"
#ifndef CONFIG_UAV_NETWORK_ONLY
#include "flight_control.h"
#endif

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static drone_setpoint_t target;
static uav_state_t state;
static bool linked, landing, landed;
static uint32_t ground_since;
static uint32_t now_ms(void) { return esp_timer_get_time() / 1000ULL; }

/* The controller owns motor I/O; the network task only changes guarded targets. */
void uav_link_alive(bool alive) {
    portENTER_CRITICAL(&lock);
    linked = alive;
    if (alive) target.last_packet_ms = now_ms();
    else if (target.armed) landing = true;
    portEXIT_CRITICAL(&lock);
}
uint16_t uav_command(uint8_t type, const uint8_t *p, uint32_t n) {
    uint16_t result = 0;
    portENTER_CRITICAL(&lock);
    if (!linked || !state.is_initialized) result = 12;
    else if ((type == 0x10 || type == 0x11 || type == 0x12 || type == 0x14) && n) result = 7;
    else if (type == 0x14) {
        if (landing || state.z > 0.08f || target.z_target > 0.01f) result = 12;
        else { target.armed = !target.armed; landed = false; }
    } else if (type == 0x10) {
        if (!target.armed || landing || target.z_target > 0.01f) result = 12;
        else { target.z_target = CONFIG_UAV_TAKEOFF_CM / 100.0f; landed = false; }
    } else if (type == 0x11) {
        if (target.armed) landing = true;
    } else if (type == 0x16) {
        if (n != 1 || p[0] > 2) result = 7;
        else if (p[0] != 1) result = 8;
    } else result = 8; /* GPS GOTO/RTL/mission and manual mode not implemented */
    portEXIT_CRITICAL(&lock);
    return result;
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
    portENTER_CRITICAL(&lock);
    uav_state_t s = state;
    bool armed = target.armed, descending = landing, on_ground = landed;
    portEXIT_CRITICAL(&lock);
    memset(p, 0, 52);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t timestamp = (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    put32(p, timestamp >> 32); put32(p + 4, timestamp);
    /* Missing GPS/environment/battery fields stay zero; GPS-fix remains clear. */
    put32(p + 16, scaled(s.z, 100, 0, 1000000));
    put16(p + 20, (uint16_t)scaled(s.roll_deg, 100, -32768, 32767));
    put16(p + 22, (uint16_t)scaled(s.pitch_deg, 100, -32768, 32767));
    float yaw = isfinite(s.yaw_deg) ? fmodf(s.yaw_deg, 360.0f) : 0;
    if (yaw < 0) yaw += 360;
    put16(p + 24, scaled(yaw, 100, 0, 35999));
    put16(p + 28, scaled(hypotf(s.vx, s.vy), 100, 0, 65535));
    p[32] = descending ? 4 : armed ? 2 : on_ground ? 6 : 0;
    p[33] = armed ? 1 : 0;
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) p[35] = (uint8_t)ap.rssi;
}
static void control_task(void *arg) {
    (void)arg;
#ifndef CONFIG_UAV_NETWORK_ONLY
    flight_control_init();
    uav_state_t cached = {0};
    uint32_t last_sample = 0;
    bool have_sample = false;
#endif
    TickType_t wake = xTaskGetTickCount();
    uint32_t previous = now_ms();
    while (1) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(4)); /* 250 Hz, requires tick=1000 Hz */
        uint32_t now = now_ms();
        float dt = fminf((uint32_t)(now - previous) / 1000.0f, 0.02f);
        previous = now;
        uav_state_t sample;
#ifdef CONFIG_UAV_NETWORK_ONLY
        portENTER_CRITICAL(&lock);
        sample = state;
        float destination = target.armed ? target.z_target : 0;
        portEXIT_CRITICAL(&lock);
        sample.z += fmaxf(-0.20f * dt, fminf(0.30f * dt, destination - sample.z));
        sample.is_initialized = true; /* synthetic, no motor driver linked */
        bool valid = true;
#else
        bool received = state_estimator_get_state(&sample);
        if (received) {
            cached = sample; last_sample = now; have_sample = true;
        } else sample = cached;
        /* A brief mutex collision is not a sensor failure. Bound reuse to 20 ms. */
        bool valid = have_sample && (uint32_t)(now - last_sample) <= 20 && sample.is_initialized &&
                     isfinite(sample.z) && isfinite(sample.roll_deg) && isfinite(sample.pitch_deg) &&
                     isfinite(sample.yaw_deg) && isfinite(sample.vx) && isfinite(sample.vy) &&
                     isfinite(sample.vz) && isfinite(sample.gyro_x) && isfinite(sample.gyro_y) &&
                     isfinite(sample.gyro_z);
#endif
        portENTER_CRITICAL(&lock);
        if (valid) state = sample;
        else { state.is_initialized = false; target.armed = false; landing = false; }
        if (target.armed && (!linked || (uint32_t)(now - target.last_packet_ms) > 500))
            landing = true;
        if (landing) {
            target.vx_target = target.vy_target = target.yaw_rate_target = 0;
            target.z_target = fmaxf(0.03f, fminf(target.z_target, state.z) - 0.20f * dt);
            if (valid && state.z <= 0.08f) {
                if (!ground_since) ground_since = now;
                if ((uint32_t)(now - ground_since) >= 500) {
                    target.armed = false; target.z_target = 0;
                    landing = false; landed = true; ground_since = 0;
                }
            } else ground_since = 0;
        }
        drone_setpoint_t setpoint = target;
        portEXIT_CRITICAL(&lock);
#ifndef CONFIG_UAV_NETWORK_ONLY
        if (valid) flight_control_step(&sample, &setpoint, dt);
        else flight_control_disarm_motors();
#else
        (void)setpoint;
#endif
    }
}
void app_main(void) {
    esp_err_t result = nvs_flash_init();
    if (result == ESP_ERR_NVS_NO_FREE_PAGES || result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        result = nvs_flash_init();
    }
    ESP_ERROR_CHECK(result);
#ifdef CONFIG_UAV_NETWORK_ONLY
    ESP_LOGW("MAIN", "NETWORK SIMULATION: synthetic telemetry, motors disabled");
#else
    ESP_ERROR_CHECK(state_estimator_init());
#endif
    if (xTaskCreatePinnedToCore(control_task, "control", 4096, NULL, 7, NULL, 1) != pdPASS) abort();
    uav_link_start();
}
