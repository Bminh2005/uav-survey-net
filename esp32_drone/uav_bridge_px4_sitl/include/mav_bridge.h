#ifndef MAV_BRIDGE_H
#define MAV_BRIDGE_H
#include <stdint.h>
#include "config.h"
#include <common/mavlink.h> /* <-- THÊM DÒNG NÀY */

#define MAX_WAYPOINTS 50

typedef struct
{
    int32_t lat_e7;
    int32_t lon_e7;
    int32_t alt_cm;
    uint16_t hold_ms;
    uint16_t action;
    int32_t radius_cm;
} waypoint_t;

typedef struct
{
    int total_count;
    int current_seq;
    uint8_t is_uploading;
    waypoint_t wp[MAX_WAYPOINTS];
} mission_state_t;

typedef struct
{
    uint64_t timestamp_ms;
    int32_t lat_e7;
    int32_t lon_e7;
    int32_t alt_cm;
    int16_t roll_cdeg;
    int16_t pitch_cdeg;
    uint16_t yaw_cdeg;
    uint16_t heading_cdeg;
    int16_t ground_speed_cm_s;
    uint16_t battery_mv;
    uint8_t flight_mode;
    uint8_t flags;
    uint8_t satellites;
    int8_t rssi;
    int16_t temp_cdeg;
    uint16_t humidity_cpct;
    uint16_t pressure_x10hpa;
    uint16_t pm25_ugm3;
    int16_t wind_cm_s;
} telemetry_state_t;

int mav_init(const char *px4_host, const char *bind_port, const char *remote_port);
int mav_fd(void);
void mav_poll(void);
const telemetry_state_t *mav_get_state(void);
int mav_is_landed(void);

void mav_send_heartbeat(void);
void mav_send_arm(int arm);
void mav_send_takeoff(int32_t alt_cm);
void mav_send_land(void);
void mav_send_rtl(void);
int mav_send_goto(int32_t lat_e7, int32_t lon_e7, int32_t alt_cm);
int mav_goto_result(void);
void mav_send_set_mode(uint8_t mode);
void mav_send_waypoint(int idx, int total, int32_t lat_e7, int32_t lon_e7,
                       int32_t alt_cm, uint16_t hold_ms);
void mav_mission_upload(const waypoint_t *wps, int count);

void mav_mission_begin_upload(int count);
void mav_mission_handle_message(const mavlink_message_t *msg);
void mav_send_hold_mode(void);
void mav_build_telemetry_payload(uint8_t out[TELEMETRY_PAYLOAD_LEN]);

#endif
