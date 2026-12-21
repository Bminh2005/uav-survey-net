#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform.h"
#include "uav_client.h"
#include "uav_protocol.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
  #include <signal.h>
#endif

#define MAX_SSE_CLIENTS 16
#define MAX_HTTP_REQ    65536u

static uav_mutex_t   g_ctrl_mu;
static uav_mutex_t   g_state_mu;
static uav_mutex_t   g_sse_mu;

static uav_client_t *g_client = NULL;
static uintptr_t     g_active_session = 0;
static int           g_authenticated = 0;
static char          g_token_hex[33] = "";
static char          g_server_ip[128] = "127.0.0.1";
static uint16_t      g_tcp_port = 8080u;
static char          g_device_id[64] = "operator";

static uav_sock_t    g_sse_clients[MAX_SSE_CLIENTS];
static uav_sock_t    g_listen_sock = UAV_INVALID_SOCK;
static volatile int  g_stop_requested = 0;
static char          g_web_path[512] = "web/index.html";

/* ================================================================== */
/* Tiện ích chuỗi & JSON                                              */
/* ================================================================== */

static void copy_str(char *dst, size_t cap, const char *src) {
    size_t n;
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void json_escape(const char *src, char *dst, size_t cap) {
    size_t out = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    if (!dst || cap == 0) return;

    while (*p && out + 7u < cap) {
        unsigned char ch = *p++;
        if (ch == '"' || ch == '\\') {
            dst[out++] = '\\';
            dst[out++] = (char)ch;
        } else if (ch == '\n') {
            dst[out++] = '\\';
            dst[out++] = 'n';
        } else if (ch == '\r') {
            dst[out++] = '\\';
            dst[out++] = 'r';
        } else if (ch == '\t') {
            dst[out++] = '\\';
            dst[out++] = 't';
        } else if (ch < 0x20u) {
            out += (size_t)snprintf(dst + out, cap - out, "\\u%04x", (unsigned)ch);
        } else {
            dst[out++] = (char)ch;
        }
    }
    dst[out] = '\0';
}

static const char *skip_ws(const char *p, const char *end) {
    while (p < end && isspace((unsigned char)*p)) {
        ++p;
    }
    return p;
}

static const char *skip_json_string(const char *p, const char *end) {
    if (p >= end || *p != '"') return NULL;
    ++p;
    while (p < end) {
        if (*p == '\\') {
            p += 2;
        } else if (*p == '"') {
            return p + 1;
        } else {
            ++p;
        }
    }
    return NULL;
}

static const char *json_find_value_in_range(const char *start, const char *end, const char *key) {
    size_t key_len = strlen(key);
    const char *p = start;
    int depth = 0;

    while (p < end) {
        if (*p == '"') {
            const char *s_start = p + 1;
            const char *s_end = skip_json_string(p, end);
            if (!s_end) return NULL;
            if (depth == 1 && (size_t)(s_end - 1 - s_start) == key_len &&
                memcmp(s_start, key, key_len) == 0) {
                const char *after = skip_ws(s_end, end);
                if (after < end && *after == ':') {
                    return skip_ws(after + 1, end);
                }
            }
            p = s_end;
            continue;
        }
        if (*p == '{' || *p == '[') {
            ++depth;
        } else if (*p == '}' || *p == ']') {
            if (depth > 0) --depth;
        }
        ++p;
    }
    return NULL;
}

static int json_get_string(const char *json, size_t len, const char *key, char *out, size_t out_cap) {
    const char *val = json_find_value_in_range(json, json + len, key);
    const char *end = json + len;
    size_t i = 0;

    if (!val || val >= end || *val != '"' || !out || out_cap == 0) {
        return -1;
    }
    ++val;
    while (val < end && *val != '"' && i + 1u < out_cap) {
        if (*val == '\\' && val + 1 < end) {
            ++val;
            if (*val == 'n') out[i++] = '\n';
            else if (*val == 'r') out[i++] = '\r';
            else if (*val == 't') out[i++] = '\t';
            else out[i++] = *val;
            ++val;
        } else {
            out[i++] = *val++;
        }
    }
    out[i] = '\0';
    return (val < end && *val == '"') ? 0 : -1;
}

static int json_get_i64_range(const char *start, const char *end, const char *key, int64_t *out_val) {
    const char *val = json_find_value_in_range(start, end, key);
    char *endptr = NULL;
    long long parsed;

    if (!val || val >= end || !out_val) {
        return -1;
    }
    if (*val != '-' && !isdigit((unsigned char)*val)) {
        return -1;
    }
    parsed = strtoll(val, &endptr, 10);
    if (endptr == val) {
        return -1;
    }
    *out_val = (int64_t)parsed;
    return 0;
}

static int json_parse_waypoints(
    const char *json,
    size_t len,
    uav_waypoint_t *out_items,
    uint16_t *out_count
) {
    const char *arr = json_find_value_in_range(json, json + len, "waypoints");
    const char *end = json + len;
    const char *p;
    uint16_t count = 0;

    if (!arr || arr >= end || *arr != '[' || !out_items || !out_count) {
        return -1;
    }
    p = arr + 1;
    while (p < end) {
        const char *obj_start;
        const char *obj_end;
        int depth = 0;
        int64_t lat = 0, lon = 0, alt = 0, hold = 0, action = 0, radius = 2;

        p = skip_ws(p, end);
        if (p >= end) return -1;
        if (*p == ']') break;
        if (*p == ',') {
            ++p;
            continue;
        }
        if (*p != '{') return -1;

        obj_start = p;
        while (p < end) {
            if (*p == '"') {
                p = skip_json_string(p, end);
                if (!p) return -1;
                continue;
            }
            if (*p == '{') ++depth;
            else if (*p == '}') {
                --depth;
                if (depth == 0) {
                    ++p;
                    break;
                }
            }
            ++p;
        }
        if (depth != 0) return -1;
        obj_end = p;

        if (count >= UAV_MAX_WAYPOINTS) {
            return -1;
        }
        if (json_get_i64_range(obj_start, obj_end, "lat_e7", &lat) != 0 ||
            json_get_i64_range(obj_start, obj_end, "lon_e7", &lon) != 0 ||
            json_get_i64_range(obj_start, obj_end, "alt_cm", &alt) != 0) {
            return -1;
        }
        json_get_i64_range(obj_start, obj_end, "hold_ms", &hold);
        json_get_i64_range(obj_start, obj_end, "action", &action);
        json_get_i64_range(obj_start, obj_end, "radius_cm", &radius);

        out_items[count].lat_e7    = (int32_t)lat;
        out_items[count].lon_e7    = (int32_t)lon;
        out_items[count].alt_cm    = (int32_t)alt;
        out_items[count].hold_ms   = (uint16_t)(hold < 0 ? 0 : hold);
        out_items[count].action    = (uint16_t)(action < 0 ? 0 : action);
        out_items[count].radius_cm = (uint32_t)(radius <= 0 ? 2 : radius);
        ++count;
    }

    if (count < 1u) {
        return -1;
    }
    *out_count = count;
    return 0;
}

static size_t format_telemetry_json(const uav_telemetry_t *t, char *buf, size_t cap) {
    char mode_esc[128];
    json_escape(uav_proto_flight_mode_label_vi(t->flight_mode), mode_esc, sizeof(mode_esc));
    int16_t x_cm = (int16_t)(((uint16_t)t->reserved[0] << 8) | t->reserved[1]);
    int16_t y_cm = (int16_t)(((uint16_t)t->reserved[2] << 8) | t->reserved[3]);
    unsigned local_pos_valid = (t->flags & 0x10u) ? 1u : 0u;
    return (size_t)snprintf(
        buf,
        cap,
        "{\"timestamp_ms\":%llu,\"lat_e7\":%d,\"lon_e7\":%d,\"alt_cm\":%d,"
        "\"roll_cdeg\":%d,\"pitch_cdeg\":%d,\"yaw_cdeg\":%u,\"heading_cdeg\":%u,"
        "\"ground_speed_cm_s\":%u,\"battery_mv\":%u,\"battery_pct\":%d,"
        "\"flight_mode\":%u,\"flight_mode_label\":\"%s\","
        "\"flags\":%u,\"satellites\":%u,\"rssi\":%d,"
        "\"temp_cdeg\":%d,\"humidity_cpct\":%u,\"pressure_x10hpa\":%u,"
        "\"pm25_ugm3\":%u,\"wind_cm_s\":%u,"
        "\"x_cm\":%d,\"y_cm\":%d,\"local_pos_valid\":%u}",
        (unsigned long long)t->timestamp_ms,
        (int)t->lat_e7,
        (int)t->lon_e7,
        (int)t->alt_cm,
        (int)t->roll_cdeg,
        (int)t->pitch_cdeg,
        (unsigned)t->yaw_cdeg,
        (unsigned)t->heading_cdeg,
        (unsigned)t->ground_speed_cm_s,
        (unsigned)t->battery_mv,
        uav_proto_battery_percent(t->battery_mv),
        (unsigned)t->flight_mode,
        mode_esc,
        (unsigned)t->flags,
        (unsigned)t->satellites,
        (int)t->rssi,
        (int)t->temp_cdeg,
        (unsigned)t->humidity_cpct,
        (unsigned)t->pressure_x10hpa,
        (unsigned)t->pm25_ugm3,
        (unsigned)t->wind_cm_s,
        (int)x_cm,
        (int)y_cm,
        local_pos_valid
    );
}

/* ================================================================== */
/* SSE Broadcast                                                      */
/* ================================================================== */

static void sse_init(void) {
    int i;
    for (i = 0; i < MAX_SSE_CLIENTS; ++i) {
        g_sse_clients[i] = UAV_INVALID_SOCK;
    }
}

static void sse_close_all(void) {
    int i;
    uav_mutex_lock(&g_sse_mu);
    for (i = 0; i < MAX_SSE_CLIENTS; ++i) {
        if (g_sse_clients[i] != UAV_INVALID_SOCK) {
            uav_sock_shutdown(g_sse_clients[i]);
            uav_sock_close(g_sse_clients[i]);
            g_sse_clients[i] = UAV_INVALID_SOCK;
        }
    }
    uav_mutex_unlock(&g_sse_mu);
}

static int sse_add_client(uav_sock_t sock) {
    int i;
    uav_mutex_lock(&g_sse_mu);
    for (i = 0; i < MAX_SSE_CLIENTS; ++i) {
        if (g_sse_clients[i] == UAV_INVALID_SOCK) {
            g_sse_clients[i] = sock;
            uav_mutex_unlock(&g_sse_mu);
            return 0;
        }
    }
    uav_mutex_unlock(&g_sse_mu);
    return -1;
}

static void sse_broadcast(const char *event_name, const char *json_data) {
    size_t ev_len = strlen(event_name);
    size_t data_len = strlen(json_data);
    size_t frame_cap = ev_len + data_len + 32u;
    char *frame = (char *)malloc(frame_cap);
    int frame_len;
    int i;

    if (!frame) return;
    frame_len = snprintf(frame, frame_cap, "event: %s\ndata: %s\n\n", event_name, json_data);
    if (frame_len <= 0) {
        free(frame);
        return;
    }

    uav_mutex_lock(&g_sse_mu);
    for (i = 0; i < MAX_SSE_CLIENTS; ++i) {
        if (g_sse_clients[i] != UAV_INVALID_SOCK) {
            if (uav_send_all(g_sse_clients[i], (const uint8_t *)frame, (size_t)frame_len) != 0) {
                uav_sock_close(g_sse_clients[i]);
                g_sse_clients[i] = UAV_INVALID_SOCK;
            }
        }
    }
    uav_mutex_unlock(&g_sse_mu);
    free(frame);
}

/* ================================================================== */
/* 11 C Callbacks từ uav_client_t -> SSE Events                       */
/* ================================================================== */

static int is_current_session(void *ud) {
    int ok;
    uav_mutex_lock(&g_state_mu);
    ok = ((uintptr_t)ud == g_active_session);
    uav_mutex_unlock(&g_state_mu);
    return ok;
}

static void cb_auth_result(void *ud, int success, const char *message, const char *token_hex) {
    char msg_esc[512];
    char tok_esc[80];
    char json[700];

    if (!is_current_session(ud)) return;

    uav_mutex_lock(&g_state_mu);
    g_authenticated = success ? 1 : 0;
    copy_str(g_token_hex, sizeof(g_token_hex), (success && token_hex) ? token_hex : "");
    uav_mutex_unlock(&g_state_mu);

    json_escape(message, msg_esc, sizeof(msg_esc));
    json_escape(token_hex, tok_esc, sizeof(tok_esc));
    snprintf(
        json,
        sizeof(json),
        "{\"success\":%s,\"message\":\"%s\",\"token_hex\":\"%s\"}",
        success ? "true" : "false",
        msg_esc,
        tok_esc
    );
    sse_broadcast("auth", json);
}

static void cb_connection_closed(void *ud, const char *reason) {
    char reason_esc[512];
    char json[600];

    if (!is_current_session(ud)) return;

    uav_mutex_lock(&g_state_mu);
    g_authenticated = 0;
    g_token_hex[0] = '\0';
    uav_mutex_unlock(&g_state_mu);

    json_escape(reason, reason_esc, sizeof(reason_esc));
    snprintf(json, sizeof(json), "{\"reason\":\"%s\"}", reason_esc);
    sse_broadcast("closed", json);
}

/* Add source identity without changing any firmware payload layout. */
static void broadcast_branch(const char *event, uint8_t branch, const char *json) {
    size_t cap = strlen(json) + 32;
    char *tagged = malloc(cap);
    if (!tagged) return;
    snprintf(tagged, cap, "{\"branch\":%u,%s", (unsigned)branch, json + 1);
    sse_broadcast(event, tagged);
    free(tagged);
}

static void cb_telemetry_source(void *ud, uint8_t branch, const uav_telemetry_t *telem) {
    char json[768];
    if (!is_current_session(ud) || !telem) return;
    format_telemetry_json(telem, json, sizeof(json));
    broadcast_branch("telemetry", branch, json);
}

static void cb_telemetry(void *ud, const uav_telemetry_t *telem) {
    cb_telemetry_source(ud, 1, telem);
}

static void cb_telemetry_timeout(void *ud, int timed_out) {
    char json[64];
    if (!is_current_session(ud)) return;
    snprintf(json, sizeof(json), "{\"timed_out\":%s}", timed_out ? "true" : "false");
    sse_broadcast("timeout", json);
}

static void cb_cmd_ack_source(void *ud, uint8_t branch, const uav_cmd_ack_t *ack) {
    char lbl_esc[256];
    char op_esc[32];
    char json[384];
    if (!is_current_session(ud) || !ack) return;
    json_escape(uav_proto_error_label_vi(ack->status), lbl_esc, sizeof(lbl_esc));
    json_escape(uav_proto_opcode_name(ack->cmd_type), op_esc, sizeof(op_esc));
    snprintf(
        json,
        sizeof(json),
        "{\"status\":%u,\"status_label\":\"%s\",\"cmd_type\":%u,\"cmd_name\":\"%s\",\"cmd_seq\":%u}",
        (unsigned)ack->status,
        lbl_esc,
        (unsigned)ack->cmd_type,
        op_esc,
        (unsigned)ack->cmd_seq
    );
    broadcast_branch("ack", branch, json);
}

static void cb_cmd_ack(void *ud, const uav_cmd_ack_t *ack) {
    cb_cmd_ack_source(ud, 1, ack);
}

static void cb_status_source(void *ud, uint8_t branch, const uav_status_res_t *st) {
    char lbl_esc[256];
    char telem_json[768];
    char json[1152];
    if (!is_current_session(ud) || !st) return;
    json_escape(uav_proto_error_label_vi(st->status), lbl_esc, sizeof(lbl_esc));
    format_telemetry_json(&st->telemetry, telem_json, sizeof(telem_json));
    snprintf(
        json,
        sizeof(json),
        "{\"status\":%u,\"status_label\":\"%s\",\"mode\":%u,\"telemetry\":%s}",
        (unsigned)st->status,
        lbl_esc,
        (unsigned)st->mode,
        telem_json
    );
    broadcast_branch("status", branch, json);
}

static void cb_status(void *ud, const uav_status_res_t *st) {
    cb_status_source(ud, 1, st);
}

static void cb_history_source(void *ud, uint8_t branch, uint16_t status, const uav_telemetry_t *samples, uint32_t count) {
    char lbl_esc[256];
    size_t cap;
    char *json;
    size_t pos = 0;
    uint32_t i;

    if (!is_current_session(ud)) return;

    json_escape(uav_proto_error_label_vi(status), lbl_esc, sizeof(lbl_esc));
    cap = 512u + (size_t)count * 256u;
    json = (char *)malloc(cap);
    if (!json) return;

    pos += (size_t)snprintf(
        json + pos,
        cap - pos,
        "{\"status\":%u,\"status_label\":\"%s\",\"count\":%u,\"samples\":[",
        (unsigned)status,
        lbl_esc,
        (unsigned)count
    );

    for (i = 0; i < count; ++i) {
        int16_t x_cm = (int16_t)(((uint16_t)samples[i].reserved[0] << 8) | samples[i].reserved[1]);
        int16_t y_cm = (int16_t)(((uint16_t)samples[i].reserved[2] << 8) | samples[i].reserved[3]);
        pos += (size_t)snprintf(
            json + pos,
            cap - pos,
            "%s{\"timestamp_ms\":%llu,\"lat_e7\":%d,\"lon_e7\":%d,\"alt_cm\":%d,"
            "\"ground_speed_cm_s\":%u,\"battery_mv\":%u,\"flight_mode\":%u,"
            "\"x_cm\":%d,\"y_cm\":%d,\"local_pos_valid\":%u}",
            (i > 0u ? "," : ""),
            (unsigned long long)samples[i].timestamp_ms,
            (int)samples[i].lat_e7,
            (int)samples[i].lon_e7,
            (int)samples[i].alt_cm,
            (unsigned)samples[i].ground_speed_cm_s,
            (unsigned)samples[i].battery_mv,
            (unsigned)samples[i].flight_mode,
            (int)x_cm,
            (int)y_cm,
            (samples[i].flags & 0x10u) ? 1u : 0u
        );
    }
    snprintf(json + pos, cap - pos, "]}");
    broadcast_branch("history", branch, json);
    free(json);
}

static void cb_history(void *ud, uint16_t status, const uav_telemetry_t *samples, uint32_t count) {
    cb_history_source(ud, 1, status, samples, count);
}

static void cb_event_source(void *ud, uint8_t branch, const uav_event_t *ev) {
    char lbl_esc[256];
    char msg_esc[512];
    char json[900];
    if (!is_current_session(ud) || !ev) return;
    json_escape(uav_proto_event_label_vi(ev->event_code), lbl_esc, sizeof(lbl_esc));
    json_escape(ev->message, msg_esc, sizeof(msg_esc));
    snprintf(
        json,
        sizeof(json),
        "{\"event_code\":%u,\"event_label\":\"%s\",\"timestamp_ms\":%llu,\"message\":\"%s\"}",
        (unsigned)ev->event_code,
        lbl_esc,
        (unsigned long long)ev->timestamp_ms,
        msg_esc
    );
    broadcast_branch("uav_event", branch, json);
}

static void cb_event(void *ud, const uav_event_t *ev) {
    cb_event_source(ud, 1, ev);
}

static void cb_error_source(void *ud, uint8_t branch, const uav_error_msg_t *err) {
    char lbl_esc[256];
    char msg_esc[512];
    char json[850];
    if (!is_current_session(ud) || !err) return;
    json_escape(uav_proto_error_label_vi(err->status), lbl_esc, sizeof(lbl_esc));
    json_escape(err->message, msg_esc, sizeof(msg_esc));
    snprintf(
        json,
        sizeof(json),
        "{\"status\":%u,\"status_label\":\"%s\",\"message\":\"%s\"}",
        (unsigned)err->status,
        lbl_esc,
        msg_esc
    );
    broadcast_branch("uav_error", branch, json);
}

static void cb_error(void *ud, const uav_error_msg_t *err) {
    cb_error_source(ud, 1, err);
}

static void cb_command_sent(void *ud, const char *desc) {
    char desc_esc[512];
    char json[576];
    if (!is_current_session(ud)) return;
    json_escape(desc, desc_esc, sizeof(desc_esc));
    snprintf(json, sizeof(json), "{\"desc\":\"%s\"}", desc_esc);
    sse_broadcast("cmd_sent", json);
}

static void cb_log(void *ud, const char *msg) {
    char msg_esc[640];
    char json[700];
    if (!is_current_session(ud)) return;
    json_escape(msg, msg_esc, sizeof(msg_esc));
    snprintf(json, sizeof(json), "{\"msg\":\"%s\"}", msg_esc);
    sse_broadcast("log", json);
}

static void cb_branch_message(void *ud, uint8_t branch, uint8_t type,
                              const uint8_t *p, uint32_t n) {
    if (!is_current_session(ud)) return;
    if (type == UAV_OP_TELEMETRY_PUSH && n == UAV_TELEMETRY_SIZE) {
        uav_telemetry_t t;
        if (!uav_proto_unpack_telemetry(p, &t)) cb_telemetry_source(ud, branch, &t);
    } else if (type == UAV_OP_CMD_ACK) {
        uav_cmd_ack_t a;
        if (!uav_proto_unpack_cmd_ack(p, n, &a)) cb_cmd_ack_source(ud, branch, &a);
    } else if (type == UAV_OP_STATUS_RES) {
        uav_status_res_t st;
        if (!uav_proto_unpack_status_res(p, n, &st)) cb_status_source(ud, branch, &st);
    } else if (type == UAV_OP_HISTORY_RES) {
        uav_telemetry_t samples[64]; uint16_t status, count;
        if (!uav_proto_unpack_history_res(p, n, &status, &count, samples, 64))
            cb_history_source(ud, branch, status, samples, count);
    } else if (type == UAV_OP_EVENT) {
        uav_event_t ev;
        if (!uav_proto_unpack_event(p, n, &ev)) cb_event_source(ud, branch, &ev);
    } else if (type == UAV_OP_ERROR) {
        uav_error_msg_t err;
        if (!uav_proto_unpack_error(p, n, &err)) cb_error_source(ud, branch, &err);
    }
}

/* ================================================================== */
/* Quản lý phiên UAV Client                                           */
/* ================================================================== */

static void destroy_active_client(void) {
    uav_client_t *old = NULL;

    uav_mutex_lock(&g_state_mu);
    old = g_client;
    g_client = NULL;
    g_authenticated = 0;
    g_token_hex[0] = '\0';
    ++g_active_session;
    uav_mutex_unlock(&g_state_mu);

    if (old) {
        uav_client_stop(old);
        uav_client_wait(old, 1500u);
        uav_client_destroy(old);
    }
}

static void build_state_json(char *out, size_t cap) {
    char ip_esc[256];
    char id_esc[128];
    char tok_esc[80];
    int running = 0;
    int auth = 0;
    uint16_t port = 8080u;

    uav_mutex_lock(&g_state_mu);
    running = (g_client && uav_client_is_running(g_client)) ? 1 : 0;
    auth = g_authenticated;
    port = g_tcp_port;
    json_escape(g_server_ip, ip_esc, sizeof(ip_esc));
    json_escape(g_device_id, id_esc, sizeof(id_esc));
    json_escape(g_token_hex, tok_esc, sizeof(tok_esc));
    uav_mutex_unlock(&g_state_mu);

    snprintf(
        out,
        cap,
        "{\"running\":%s,\"authenticated\":%s,\"token_hex\":\"%s\","
        "\"server_ip\":\"%s\",\"tcp_port\":%u,\"device_id\":\"%s\"}",
        running ? "true" : "false",
        auth ? "true" : "false",
        tok_esc,
        ip_esc,
        (unsigned)port,
        id_esc
    );
}

/* ================================================================== */
/* HTTP Response & Router                                             */
/* ================================================================== */

static void send_http_response(
    uav_sock_t sock,
    int code,
    const char *status_text,
    const char *content_type,
    const uint8_t *body,
    size_t body_len
) {
    char hdr[512];
    int hdr_len = snprintf(
        hdr,
        sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %u\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        code,
        status_text,
        content_type,
        (unsigned)body_len
    );
    if (hdr_len > 0) {
        uav_send_all(sock, (const uint8_t *)hdr, (size_t)hdr_len);
    }
    if (body && body_len > 0u) {
        uav_send_all(sock, body, body_len);
    }
}

static void send_json(uav_sock_t sock, int code, const char *status_text, const char *json) {
    send_http_response(
        sock,
        code,
        status_text,
        "application/json; charset=utf-8",
        (const uint8_t *)json,
        strlen(json)
    );
}

static void send_json_error(uav_sock_t sock, int code, const char *status_text, const char *err_msg) {
    char esc[256];
    char json[320];
    json_escape(err_msg, esc, sizeof(esc));
    snprintf(json, sizeof(json), "{\"ok\":false,\"error\":\"%s\"}", esc);
    send_json(sock, code, status_text, json);
}

static int serve_index_html(uav_sock_t sock) {
    FILE *fp = fopen(g_web_path, "rb");
    long fsize;
    uint8_t *buf;
    size_t rd;

    if (!fp) {
        send_json_error(sock, 404, "Not Found", "Khong tim thay web/index.html");
        return -1;
    }
    fseek(fp, 0, SEEK_END);
    fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize <= 0 || fsize > 4 * 1024 * 1024) {
        fclose(fp);
        send_json_error(sock, 500, "Internal Server Error", "Kich thuoc index.html khong hop le");
        return -1;
    }
    buf = (uint8_t *)malloc((size_t)fsize);
    if (!buf) {
        fclose(fp);
        send_json_error(sock, 500, "Internal Server Error", "Het bo nho");
        return -1;
    }
    rd = fread(buf, 1u, (size_t)fsize, fp);
    fclose(fp);
    send_http_response(sock, 200, "OK", "text/html; charset=utf-8", buf, rd);
    free(buf);
    return 0;
}

static uint32_t dispatch_simple_cmd(const char *path, const char *body, size_t body_len, int *out_bad_req) {
    uint32_t seq = 0;
    uint8_t type = 0, targets = 2;
    uint8_t payload[2 + UAV_MAX_WAYPOINTS * UAV_WAYPOINT_SIZE];
    size_t size = 0;
    const char *value = json_find_value_in_range(body, body + body_len, "targets");
    *out_bad_req = 0;
    /* Missing target defaults to SIM; malformed targets must never enable REAL. */
    if (value) {
        const char *tail = value < body + body_len ? skip_ws(value + 1, body + body_len) : value;
        if (value >= body + body_len || *value < '1' || *value > '3' ||
            tail >= body + body_len || (*tail != ',' && *tail != '}')) {
            *out_bad_req = 1;
            return 0;
        }
        targets = (uint8_t)(*value - '0');
    }
    uav_mutex_lock(&g_state_mu);
    if (!g_client || !g_authenticated) goto done;
    if (!strcmp(path, "/api/cmd/arm")) type = UAV_OP_CMD_ARM;
    else if (!strcmp(path, "/api/cmd/calib")) {
        if (targets != 1) *out_bad_req = 1;
        else type = UAV_OP_CMD_CALIB;
    }
    else if (!strcmp(path, "/api/cmd/takeoff")) type = UAV_OP_CMD_TAKEOFF;
    else if (!strcmp(path, "/api/cmd/land")) type = UAV_OP_CMD_LAND;
    else if (!strcmp(path, "/api/cmd/rtl")) type = UAV_OP_CMD_RTL;
    else if (!strcmp(path, "/api/cmd/status")) seq = uav_client_send_get_status(g_client);
    else if (!strcmp(path, "/api/cmd/set_mode")) {
        int64_t mode = -1;
        if (json_get_i64_range(body, body + body_len, "mode", &mode) || mode < 0 || mode > 2)
            *out_bad_req = 1;
        else { type = UAV_OP_CMD_SET_MODE; size = 1; uav_proto_pack_set_mode((uint8_t)mode, payload); }
    } else if (!strcmp(path, "/api/cmd/goto")) {
        int64_t lat, lon, alt;
        if (json_get_i64_range(body, body + body_len, "lat_e7", &lat) ||
            json_get_i64_range(body, body + body_len, "lon_e7", &lon) ||
            json_get_i64_range(body, body + body_len, "alt_cm", &alt) ||
            lat < -900000000 || lat > 900000000 || lon < -1800000000 || lon > 1800000000 ||
            alt < 0 || alt > 1000000 ||
            uav_proto_pack_goto((int32_t)lat, (int32_t)lon, (int32_t)alt, payload))
            *out_bad_req = 1;
        else { type = UAV_OP_CMD_GOTO; size = UAV_CMD_GOTO_SIZE; }
    } else if (!strcmp(path, "/api/cmd/waypoints")) {
        uav_waypoint_t items[UAV_MAX_WAYPOINTS];
        uint16_t count = 0;
        if (json_parse_waypoints(body, body_len, items, &count) ||
            uav_proto_pack_waypoints(items, count, payload, sizeof(payload), &size))
            *out_bad_req = 1;
        else type = UAV_OP_CMD_WAYPOINT;
    } else if (!strcmp(path, "/api/cmd/history")) {
        int64_t from_ms = 0, to_ms = 0, max_samples = 50;
        json_get_i64_range(body, body + body_len, "from_ms", &from_ms);
        if (json_get_i64_range(body, body + body_len, "to_ms", &to_ms)) *out_bad_req = 1;
        else {
            json_get_i64_range(body, body + body_len, "max_samples", &max_samples);
            if (from_ms < 0) from_ms = 0;
            if (to_ms < from_ms || max_samples <= 0) *out_bad_req = 1;
            else seq = uav_client_send_get_history(g_client, (uint64_t)from_ms, (uint64_t)to_ms, (uint32_t)max_samples);
        }
    } else *out_bad_req = 1;
    if (type && !*out_bad_req)
        seq = uav_client_send_targeted(g_client, targets, type, payload, (uint32_t)size);
done:
    uav_mutex_unlock(&g_state_mu);
    return seq;
}

static int find_header_end(const char *buf, size_t len) {
    size_t i;
    for (i = 0; i + 3u < len; ++i) {
        if (buf[i] == '\r' && buf[i + 1u] == '\n' && buf[i + 2u] == '\r' && buf[i + 3u] == '\n') {
            return (int)i;
        }
    }
    return -1;
}

static size_t parse_content_length(const char *hdrs, size_t hdr_len) {
    size_t i = 0;
    while (i < hdr_len) {
        const char *line = hdrs + i;
        size_t line_len = 0;
        while (i + line_len < hdr_len && hdrs[i + line_len] != '\n') {
            ++line_len;
        }
        if (line_len > 15u) {
            static const char target[] = "content-length:";
            size_t j;
            int match = 1;
            for (j = 0; j < 15u; ++j) {
                if (tolower((unsigned char)line[j]) != target[j]) {
                    match = 0;
                    break;
                }
            }
            if (match) {
                return (size_t)strtoul(line + 15, NULL, 10);
            }
        }
        i += line_len + 1u;
    }
    return 0u;
}

static void handle_http_client(void *arg) {
    uav_sock_t sock = (uav_sock_t)(uintptr_t)arg;
    char *req = (char *)malloc(MAX_HTTP_REQ + 1u);
    size_t total = 0;
    int hdr_end = -1;
    char method[16] = "";
    char path[256] = "";
    size_t content_len = 0;
    const char *body = NULL;
    size_t body_have;
    int keep_open = 0;

    if (!req) {
        uav_sock_close(sock);
        return;
    }

    uav_sock_set_recv_timeout(sock, 5000u);

    while (total < MAX_HTTP_REQ) {
        int n = uav_sock_recv_bytes(sock, (uint8_t *)req + total, MAX_HTTP_REQ - total);
        if (n <= 0) break;
        total += (size_t)n;
        req[total] = '\0';
        hdr_end = find_header_end(req, total);
        if (hdr_end >= 0) break;
    }

    if (hdr_end < 0) {
        free(req);
        uav_sock_close(sock);
        return;
    }

    if (sscanf(req, "%15s %255s", method, path) != 2) {
        send_json_error(sock, 400, "Bad Request", "HTTP request khong hop le");
        goto done;
    }
    {
        char *qmark = strchr(path, '?');
        if (qmark) *qmark = '\0';
    }

    content_len = parse_content_length(req, (size_t)hdr_end);
    if (content_len > MAX_HTTP_REQ - (size_t)hdr_end - 4u) {
        send_json_error(sock, 413, "Payload Too Large", "Body vuot gioi han");
        goto done;
    }

    body = req + hdr_end + 4;
    body_have = total - (size_t)(hdr_end + 4);
    if (body_have < content_len) {
        if (uav_recv_exact(sock, (uint8_t *)req + total, content_len - body_have) != 0) {
            goto done;
        }
        total += (content_len - body_have);
        req[total] = '\0';
    }

    if (strcmp(method, "GET") == 0 && (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) {
        serve_index_html(sock);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/events") == 0) {
        static const char sse_hdr[] =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/event-stream; charset=utf-8\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: keep-alive\r\n\r\n: connected\n\n";
        char state_json[768];
        char init_ev[900];
        if (uav_send_all(sock, (const uint8_t *)sse_hdr, sizeof(sse_hdr) - 1u) == 0) {
            build_state_json(state_json, sizeof(state_json));
            snprintf(init_ev, sizeof(init_ev), "event: state\ndata: %s\n\n", state_json);
            if (uav_send_all(sock, (const uint8_t *)init_ev, strlen(init_ev)) == 0 &&
                sse_add_client(sock) == 0) {
                keep_open = 1;
            }
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/state") == 0) {
        char state_json[768];
        build_state_json(state_json, sizeof(state_json));
        send_json(sock, 200, "OK", state_json);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/connect") == 0) {
        char ip[128] = "127.0.0.1";
        char user[64] = "";
        char pass[128] = "";
        int64_t port = 8080;

        json_get_string(body, content_len, "ip", ip, sizeof(ip));
        json_get_i64_range(body, body + content_len, "port", &port);
        json_get_string(body, content_len, "user", user, sizeof(user));
        json_get_string(body, content_len, "pass", pass, sizeof(pass));

        if (ip[0] == '\0' || user[0] == '\0' || port < 1 || port > 65535) {
            send_json_error(sock, 400, "Bad Request", "Thieu Server IP, Port hoac User ID");
            goto done;
        }

        uav_mutex_lock(&g_ctrl_mu);
        destroy_active_client();

        uav_mutex_lock(&g_state_mu);
        copy_str(g_server_ip, sizeof(g_server_ip), ip);
        g_tcp_port = (uint16_t)port;
        copy_str(g_device_id, sizeof(g_device_id), user);
        {
            uintptr_t sid = g_active_session;
            uav_client_config_t cfg;
            uav_client_callbacks_t cbs;
            uav_client_t *cl;

            memset(&cfg, 0, sizeof(cfg));
            cfg.server_ip = ip;
            cfg.device_id = user;
            cfg.password = pass;
            cfg.salt_hex = UAV_DEFAULT_SALT_HEX;
            cfg.uav_id = 0u; /* Tagged real + simulation streams. */
            cfg.connect_timeout_ms = 5000u;
            cfg.telemetry_timeout_ms = 3000u;
            cfg.tcp_port = (uint16_t)port;
            cfg.rate_hz = 0u;

            memset(&cbs, 0, sizeof(cbs));
            cbs.user_data = (void *)sid;
            cbs.on_auth_result = cb_auth_result;
            cbs.on_connection_closed = cb_connection_closed;
            cbs.on_telemetry = cb_telemetry;
            cbs.on_telemetry_timeout = cb_telemetry_timeout;
            cbs.on_cmd_ack = cb_cmd_ack;
            cbs.on_status = cb_status;
            cbs.on_history = cb_history;
            cbs.on_event = cb_event;
            cbs.on_error = cb_error;
            cbs.on_command_sent = cb_command_sent;
            cbs.on_log = cb_log;
            cbs.on_branch_message = cb_branch_message;

            cl = uav_client_create(&cfg, &cbs);
            g_client = cl;
            uav_mutex_unlock(&g_state_mu);

            if (!cl || uav_client_start(cl) != 0) {
                destroy_active_client();
                uav_mutex_unlock(&g_ctrl_mu);
                send_json_error(sock, 500, "Internal Server Error", "Khong khoi dong duoc luong C TCP");
                goto done;
            }
        }
        uav_mutex_unlock(&g_ctrl_mu);
        send_json(sock, 200, "OK", "{\"ok\":true}");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/disconnect") == 0) {
        uav_mutex_lock(&g_ctrl_mu);
        destroy_active_client();
        uav_mutex_unlock(&g_ctrl_mu);
        send_json(sock, 200, "OK", "{\"ok\":true}");
    } else if (strcmp(method, "POST") == 0 && strncmp(path, "/api/cmd/", 9) == 0) {
        int bad_req = 0;
        uint32_t seq = dispatch_simple_cmd(path, body, content_len, &bad_req);
        if (bad_req) {
            send_json_error(sock, 400, "Bad Request", "Tham so lenh khong hop le");
        } else if (seq == 0u) {
            send_json_error(sock, 409, "Conflict", "Chua ket noi hoac chua xac thuc voi Server");
        } else {
            char ok_json[64];
            snprintf(ok_json, sizeof(ok_json), "{\"ok\":true,\"seq\":%u}", (unsigned)seq);
            send_json(sock, 200, "OK", ok_json);
        }
    } else {
        send_json_error(sock, 404, "Not Found", "Endpoint khong ton tai");
    }

done:
    free(req);
    if (!keep_open) {
        uav_sock_close(sock);
    }
}

/* ================================================================== */
/* Khởi chạy & Dừng sạch                                              */
/* ================================================================== */

#ifdef _WIN32
static BOOL WINAPI win_ctrl_handler(DWORD ctrl_type) {
    (void)ctrl_type;
    g_stop_requested = 1;
    if (g_listen_sock != UAV_INVALID_SOCK) {
        uav_sock_close(g_listen_sock);
        g_listen_sock = UAV_INVALID_SOCK;
    }
    return TRUE;
}
#else
static void posix_sig_handler(int sig) {
    (void)sig;
    g_stop_requested = 1;
}
#endif

static void resolve_web_path(const char *cli_path) {
    FILE *fp;
    if (cli_path && cli_path[0] != '\0') {
        copy_str(g_web_path, sizeof(g_web_path), cli_path);
        return;
    }
    fp = fopen("web/index.html", "rb");
    if (fp) {
        fclose(fp);
        copy_str(g_web_path, sizeof(g_web_path), "web/index.html");
        return;
    }
    fp = fopen("../web/index.html", "rb");
    if (fp) {
        fclose(fp);
        copy_str(g_web_path, sizeof(g_web_path), "../web/index.html");
    }
}

int main(int argc, char **argv) {
    uint16_t http_port = 8088u;
    const char *cli_web = NULL;
    int i;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            long p = strtol(argv[++i], NULL, 10);
            if (p >= 1 && p <= 65535) http_port = (uint16_t)p;
        } else if (strcmp(argv[i], "--web") == 0 && i + 1 < argc) {
            cli_web = argv[++i];
        }
    }

    resolve_web_path(cli_web);

    if (uav_net_init() != 0) {
        fprintf(stderr, "Loi khoi tao network stack\n");
        return 1;
    }

    uav_mutex_init(&g_ctrl_mu);
    uav_mutex_init(&g_state_mu);
    uav_mutex_init(&g_sse_mu);
    sse_init();

#ifdef _WIN32
    SetConsoleCtrlHandler(win_ctrl_handler, TRUE);
#else
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = posix_sig_handler;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        signal(SIGPIPE, SIG_IGN);
    }
#endif

    if (uav_tcp_listen("127.0.0.1", http_port, &g_listen_sock) != 0) {
        fprintf(stderr, "Khong mo duoc HTTP server tai 127.0.0.1:%u\n", (unsigned)http_port);
        return 1;
    }

    printf("[GCS Web C] Dang chay tai http://127.0.0.1:%u (Web UI: %s)\n", (unsigned)http_port, g_web_path);
    printf("[GCS Web C] Nhan Ctrl+C de dung.\n");
    fflush(stdout);

    while (!g_stop_requested) {
        uav_sock_t cs = uav_tcp_accept(g_listen_sock);
        if (cs == UAV_INVALID_SOCK) {
            if (g_stop_requested) break;
            continue;
        }
        if (uav_thread_spawn_detached(handle_http_client, (void *)(uintptr_t)cs) != 0) {
            uav_sock_close(cs);
        }
    }

    uav_mutex_lock(&g_ctrl_mu);
    destroy_active_client();
    uav_mutex_unlock(&g_ctrl_mu);

    sse_close_all();
    if (g_listen_sock != UAV_INVALID_SOCK) {
        uav_sock_close(g_listen_sock);
        g_listen_sock = UAV_INVALID_SOCK;
    }

    uav_mutex_destroy(&g_sse_mu);
    uav_mutex_destroy(&g_state_mu);
    uav_mutex_destroy(&g_ctrl_mu);
    uav_net_cleanup();
    return 0;
}
