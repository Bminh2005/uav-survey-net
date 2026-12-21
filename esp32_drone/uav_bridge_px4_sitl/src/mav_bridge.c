#include "mav_bridge.h"
#include "protocol.h"
#include "net.h"
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <common/mavlink.h>
#include <stdlib.h>     /* atoi */
#include <netinet/in.h> /* struct sockaddr_in */

#define PX4_SYSID 1
#define PX4_COMPID 1
#define BRIDGE_SYSID 255
#define BRIDGE_COMPID 200
#define DEG2CDEG(x) ((int16_t)((x) * 18000.0f / 3.14159265f))

static int g_fd = -1;
static telemetry_state_t g_state;
static mission_state_t g_mission = {0};
static struct sockaddr_in g_px4_addr;
static int g_px4_addr_known = 0;
static int32_t g_home_msl_mm;
static int g_goto_result = -1;
static uint32_t g_custom_mode;
static uint8_t g_landed_state;
static int g_px4_seen;

/* PX4 custom_mode: main mode in bits 16..23, auto submode in bits 24..31.
 * Wire telemetry modes: DISARMED/AUTO/HOLD/RTL/LAND/MANUAL/LANDED = 0..6. */
static void update_flight_mode(void)
{
    unsigned main_mode = (g_custom_mode >> 16) & 255;
    unsigned sub_mode = g_custom_mode >> 24;
    g_state.flags &= (uint8_t)~4u;
    if (!(g_state.flags & 1))
        g_state.flight_mode = g_landed_state == MAV_LANDED_STATE_ON_GROUND ? 6 : 0;
    else if (g_landed_state == MAV_LANDED_STATE_LANDING || (main_mode == 4 && sub_mode == 6))
        g_state.flight_mode = 4;
    else if (main_mode == 4 && sub_mode == 5) {
        g_state.flight_mode = 3;
        g_state.flags |= 4;
    } else if ((main_mode == 4 && sub_mode == 3) || main_mode == 3)
        g_state.flight_mode = 2;
    else
        g_state.flight_mode = main_mode == 4 ? 1 : 5;
}
static uint64_t wall_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
}

int mav_init(const char *host, const char *bind_port, const char *remote_port)
{
    if (!host || !*host)
        host = "127.0.0.1";
    if (!remote_port || !*remote_port) {
        static char derived[16];
        snprintf(derived, sizeof(derived), "%d", atoi(bind_port) + 40);
        remote_port = derived;
    }

    g_fd = net_udp_bind((uint16_t)atoi(bind_port));
    if (g_fd < 0)
        return -1;

    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_NUMERICSERV;
    int erc = getaddrinfo(host, remote_port, &hints, &res);
    if (erc != 0) {
        fprintf(stderr, "[mav] resolve %s:%s: %s\n", host, remote_port, gai_strerror(erc));
        close(g_fd);
        g_fd = -1;
        return -1;
    }
    memcpy(&g_px4_addr, res->ai_addr, sizeof(g_px4_addr));
    freeaddrinfo(res);
    g_px4_addr_known = 1;

    memset(&g_state, 0, sizeof(g_state));
    g_home_msl_mm = 0;
    g_goto_result = -1;
    g_custom_mode = 0;
    g_landed_state = MAV_LANDED_STATE_UNDEFINED;
    g_px4_seen = 0;
    fprintf(stderr, "[mav] bind UDP :%s, chủ động gửi heartbeat tới PX4 %s:%s\n",
            bind_port, host, remote_port);
    return 0;
}

int mav_fd(void) { return g_fd; }
const telemetry_state_t *mav_get_state(void) { return &g_state; }
int mav_is_landed(void) { return g_landed_state == MAV_LANDED_STATE_ON_GROUND; }

static void mav_send_message(const mavlink_message_t *m)
{
    if (g_fd < 0 || !g_px4_addr_known)
        return; /* chưa biết PX4 ở đâu */
    uint8_t buf[MAVLINK_MAX_PACKET_LEN];
    uint16_t len = mavlink_msg_to_send_buffer(buf, m);
    sendto(g_fd, buf, len, MSG_NOSIGNAL,
           (struct sockaddr *)&g_px4_addr, sizeof(g_px4_addr));
}

void mav_send_heartbeat(void)
{
    mavlink_message_t m;
    mavlink_msg_heartbeat_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m,
                               MAV_TYPE_GCS, MAV_AUTOPILOT_INVALID,
                               0, 0, MAV_STATE_ACTIVE);
    mav_send_message(&m);
}

void mav_poll(void)
{
    uint8_t buf[2048];
    mavlink_message_t msg;
    mavlink_status_t st;
    struct sockaddr_in src;         /* <-- khai báo src */
    socklen_t srclen = sizeof(src); /* <-- khai báo srclen */
    ssize_t n;

    while ((n = recvfrom(g_fd, buf, sizeof(buf), MSG_DONTWAIT,
                         (struct sockaddr *)&src, &srclen)) > 0)
    {

        /* Lần đầu nhận được gói → ghi log nguồn PX4 thực tế. */
        if (!g_px4_seen)
        {
            g_px4_addr = src;
            g_px4_addr_known = 1;
            g_px4_seen = 1;
            char ipbuf[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
            fprintf(stderr, "[mav] nhận MAVLink từ PX4 %s:%u — gửi heartbeat chào\n",
                    ipbuf, ntohs(src.sin_port));
            mav_send_heartbeat();
        }

        for (ssize_t i = 0; i < n; i++)
        {
            if (!mavlink_parse_char(MAVLINK_COMM_0, buf[i], &msg, &st))
                continue;
            switch (msg.msgid)
            {
            case MAVLINK_MSG_ID_HEARTBEAT:
            {
                mavlink_heartbeat_t heartbeat;
                mavlink_msg_heartbeat_decode(&msg, &heartbeat);
                if (msg.sysid != PX4_SYSID || heartbeat.autopilot != MAV_AUTOPILOT_PX4)
                    break;
                g_custom_mode = heartbeat.custom_mode;
                g_state.flags = (g_state.flags & (uint8_t)~1u) |
                    ((heartbeat.base_mode & MAV_MODE_FLAG_SAFETY_ARMED) ? 1 : 0);
                update_flight_mode();
                break;
            }
            case MAVLINK_MSG_ID_EXTENDED_SYS_STATE:
            {
                mavlink_extended_sys_state_t extended;
                mavlink_msg_extended_sys_state_decode(&msg, &extended);
                if (msg.sysid != PX4_SYSID)
                    break;
                g_landed_state = extended.landed_state;
                update_flight_mode();
                break;
            }
            case MAVLINK_MSG_ID_GLOBAL_POSITION_INT:
            {
                mavlink_global_position_int_t p;
                mavlink_msg_global_position_int_decode(&msg, &p);
                g_state.lat_e7 = p.lat;
                g_state.lon_e7 = p.lon;
                /* Wire/server accepts nonnegative AGL; estimator can dip below home. */
                g_state.alt_cm = p.relative_alt > 0 ? p.relative_alt / 10 : 0;
                g_home_msl_mm = p.alt - p.relative_alt; /* PX4 home MSL, including below-home estimates. */
                g_state.heading_cdeg = p.hdg; /* Already centidegrees; 65535 = unknown. */
                g_state.timestamp_ms = wall_ms();
                break;
            }
            case MAVLINK_MSG_ID_ATTITUDE:
            {
                mavlink_attitude_t a;
                mavlink_msg_attitude_decode(&msg, &a);
                g_state.roll_cdeg = DEG2CDEG(a.roll);
                g_state.pitch_cdeg = DEG2CDEG(a.pitch);
                /* MAVLink yaw is signed radians; wire yaw is 0..35999 cdeg. */
                int32_t yaw = DEG2CDEG(a.yaw);
                g_state.yaw_cdeg = (uint16_t)((yaw + 36000) % 36000);
                break;
            }
            case MAVLINK_MSG_ID_GPS_RAW_INT:
            {
                mavlink_gps_raw_int_t g;
                mavlink_msg_gps_raw_int_decode(&msg, &g);
                g_state.satellites = g.satellites_visible == 255 ? 0 : g.satellites_visible;
                g_state.flags = (g_state.flags & (uint8_t)~2u) | (g.fix_type >= 3 ? 2 : 0);
                break;
            }
            case MAVLINK_MSG_ID_SYS_STATUS:
            {
                mavlink_sys_status_t s;
                mavlink_msg_sys_status_decode(&msg, &s);
                g_state.battery_mv = (uint16_t)s.voltage_battery;
                g_state.flags = (g_state.flags & (uint8_t)~8u) |
                    ((s.battery_remaining >= 0 && s.battery_remaining <= 20) ? 8 : 0);
                break;
            }
            case MAVLINK_MSG_ID_VFR_HUD:
            {
                mavlink_vfr_hud_t v;
                mavlink_msg_vfr_hud_decode(&msg, &v);
                g_state.ground_speed_cm_s = (int16_t)(v.groundspeed * 100.0f);
                break;
            }
            case MAVLINK_MSG_ID_COMMAND_ACK:
            {
                mavlink_command_ack_t ack;
                mavlink_msg_command_ack_decode(&msg, &ack);
                if (msg.sysid == PX4_SYSID && msg.compid == PX4_COMPID &&
                    ack.command == MAV_CMD_DO_REPOSITION &&
                    (!ack.target_component || ack.target_component == BRIDGE_COMPID) &&
                    ack.result != MAV_RESULT_IN_PROGRESS) {
                    g_goto_result = ack.result == MAV_RESULT_ACCEPTED ? 0 :
                        ack.result == MAV_RESULT_TEMPORARILY_REJECTED ? 12 : 13;
                    fprintf(stderr, "[mav] REPOSITION ACK result=%u\n", ack.result);
                }
                break;
            }
            case MAVLINK_MSG_ID_MISSION_REQUEST_INT:
            case MAVLINK_MSG_ID_MISSION_ACK:
                mav_mission_handle_message(&msg);
                break;
            default:
                break;
            }
        }
    }
}
void mav_send_arm(int arm)
{
    mavlink_message_t m;
    mavlink_msg_command_long_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m,
                                  PX4_SYSID, PX4_COMPID,          /* target_system, target_component */
                                  MAV_CMD_COMPONENT_ARM_DISARM, 0, /* command, confirmation */
                                  arm ? 1.0f : 0.0f,               /* param1: 1=arm, 0=disarm */
                                  21196.0f,                        /* param2: force flag */
                                  0, 0, 0, 0, 0);                  /* param3..7 */
    mav_send_message(&m);
}
void mav_send_takeoff(int32_t alt_agl_cm)
{
    /* Same relative-home altitude as the ESP32 protocol; retain current XY/yaw. */
    float target_msl_m = g_home_msl_mm / 1000.0f + alt_agl_cm / 100.0f;
    mavlink_message_t m;
    mavlink_msg_command_long_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID, PX4_COMPID,
                                  MAV_CMD_NAV_TAKEOFF, 0,
                                  0, 0, 0, NAN, NAN, NAN, target_msl_m);
    mav_send_message(&m);
}

void mav_send_land(void)
{
    mavlink_message_t m;
    mavlink_msg_command_long_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m,
                                  PX4_SYSID, PX4_COMPID,
                                  MAV_CMD_NAV_LAND, 0,
                                  0, 0, 0, NAN, NAN, NAN, 0); /* Land at current XY. */
    mav_send_message(&m);
}
void mav_send_hold_mode(void)
{
    mavlink_message_t m;
    /* PX4 main_mode=4 (AUTO), sub_mode=3 (LOITER) = POSCTL-like */
    uint32_t custom = (4u << 16) | (3u << 24);
    mavlink_msg_set_mode_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID,
                              MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, custom);
    mav_send_message(&m);
}
void mav_send_rtl(void)
{
    mavlink_message_t m;
    uint32_t custom = (4u << 16) | (5u << 24); /* AUTO + AUTO_RTL */
    mavlink_msg_set_mode_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID,
                              MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, custom);
    mav_send_message(&m);
}

int mav_send_goto(int32_t lat_e7, int32_t lon_e7, int32_t alt_cm)
{
    if (!g_px4_addr_known || !(g_state.flags & 1) || !(g_state.flags & 2) ||
        g_landed_state != MAV_LANDED_STATE_IN_AIR)
        return 12; /* ERR_BUSY: take off and acquire a valid position first. */
    mavlink_message_t m;
    /* A guided reposition works in PX4 Hold. A one-shot Offboard setpoint does not. */
    mavlink_msg_command_int_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID, PX4_COMPID,
        MAV_FRAME_GLOBAL_INT, MAV_CMD_DO_REPOSITION, 0, 0,
        -1, MAV_DO_REPOSITION_FLAGS_CHANGE_MODE, 0,
        g_state.yaw_cdeg * (3.14159265f / 18000.0f),
        lat_e7, lon_e7, g_home_msl_mm / 1000.0f + alt_cm / 100.0f);
    g_goto_result = -1;
    fprintf(stderr, "[mav] GOTO lat=%d lon=%d relative_alt=%dcm\n", lat_e7, lon_e7, alt_cm);
    mav_send_message(&m);
    return 0;
}
int mav_goto_result(void) { return g_goto_result; }

void mav_send_set_mode(uint8_t mode)
{
    uint32_t custom;
    switch (mode)
    {
    case FM_AUTO:
        custom = (4u << 16) | (4u << 24);
        break;
    case FM_HOLD:
        custom = (4u << 16) | (3u << 24);
        break;
    case FM_MANUAL:
        custom = (1u << 16);
        break;
    default:
        return;
    }
    mavlink_message_t m;
    mavlink_msg_set_mode_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID,
                              MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, custom);
    mav_send_message(&m);
}

/* ============================================================
 *  MISSION UPLOAD — handshake: COUNT → REQUEST_INT → ITEM_INT → ACK
 * ============================================================ */

/* Gửi MISSION_ITEM_INT cho 1 waypoint tại seq cụ thể */
static void mav_send_mission_item(int seq)
{
    if (seq < 0 || seq >= g_mission.total_count)
        return;
    const waypoint_t *w = &g_mission.wp[seq];

    mavlink_message_t m;
    mavlink_msg_mission_item_int_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID, PX4_COMPID,
                                      (uint16_t)seq,
                                      MAV_FRAME_GLOBAL_RELATIVE_ALT_INT,
                                      MAV_CMD_NAV_WAYPOINT,
                                      /*current=*/(seq == 0) ? 1 : 0,
                                      /*autocontinue=*/1,
                                      /*param1..4=*/0, 0, 0, 0,
                                      w->lat_e7, w->lon_e7, w->alt_cm / 100.0f,
                                      MAV_MISSION_TYPE_MISSION);
    mav_send_message(&m);
}

/* Bắt đầu upload — gửi MISSION_COUNT (8 args: có opaque_id) */
void mav_mission_begin_upload(int count)
{
    if (count <= 0 || count > MAX_WAYPOINTS)
        return;
    g_mission.total_count = count;
    g_mission.current_seq = 0;
    g_mission.is_uploading = 1;

    mavlink_message_t m;
    mavlink_msg_mission_count_pack(BRIDGE_SYSID, BRIDGE_COMPID, &m, PX4_SYSID, PX4_COMPID,
                                   (uint16_t)count,
                                   MAV_MISSION_TYPE_MISSION,
                                   0 /* opaque_id */);
    mav_send_message(&m);
    fprintf(stderr, "[MAV] Bắt đầu upload %d waypoint\n", count);
}

/* API mới: copy danh sách waypoint vào buffer + bắt đầu upload */
void mav_mission_upload(const waypoint_t *wps, int count)
{
    if (!wps || count <= 0 || count > MAX_WAYPOINTS)
        return;
    for (int i = 0; i < count; i++)
        g_mission.wp[i] = wps[i];
    mav_mission_begin_upload(count);
}

void mav_mission_handle_message(const mavlink_message_t *msg)
{
    if (!g_mission.is_uploading)
        return;

    if (msg->msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT)
    {
        mavlink_mission_request_int_t req;
        mavlink_msg_mission_request_int_decode(msg, &req);
        mav_send_mission_item(req.seq);
        g_mission.current_seq = req.seq;
        fprintf(stderr, "[MAV] gửi item seq=%d\n", req.seq);
    }
    else if (msg->msgid == MAVLINK_MSG_ID_MISSION_ACK)
    {
        mavlink_mission_ack_t ack;
        mavlink_msg_mission_ack_decode(msg, &ack);
        if (ack.type == MAV_MISSION_ACCEPTED)
            fprintf(stderr, "[MAV] upload OK (%d wp)\n", g_mission.total_count);
        else
            fprintf(stderr, "[MAV] upload FAIL type=%d\n", ack.type);
        g_mission.is_uploading = 0;
    }
}

/* ============================================================
 *  Telemetry serialize (52 byte BE) — wire format §5.2 BTL
 * ============================================================ */
void mav_build_telemetry_payload(uint8_t out[TELEMETRY_PAYLOAD_LEN])
{
    memset(out, 0, TELEMETRY_PAYLOAD_LEN);
    put_u64(out, 0, g_state.timestamp_ms);
    put_i32(out, 8, g_state.lat_e7);
    put_i32(out, 12, g_state.lon_e7);
    put_i32(out, 16, g_state.alt_cm);
    put_u16(out, 20, (uint16_t)g_state.roll_cdeg);
    put_u16(out, 22, (uint16_t)g_state.pitch_cdeg);
    put_u16(out, 24, (uint16_t)g_state.yaw_cdeg);
    put_u16(out, 26, (uint16_t)g_state.heading_cdeg);
    put_u16(out, 28, (uint16_t)g_state.ground_speed_cm_s);
    put_u16(out, 30, g_state.battery_mv);
    out[32] = g_state.flight_mode;
    out[33] = g_state.flags;
    out[34] = g_state.satellites;
    out[35] = (uint8_t)g_state.rssi;
    put_u16(out, 36, (uint16_t)g_state.temp_cdeg);
    put_u16(out, 38, g_state.humidity_cpct);
    put_u16(out, 40, g_state.pressure_x10hpa);
    put_u16(out, 42, g_state.pm25_ugm3);
    put_u16(out, 44, (uint16_t)g_state.wind_cm_s);
    /* 46..51 reserved */
}
