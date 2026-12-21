#include "uav_protocol.h"
#include "sha256.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t uav_be16_read(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

uint32_t uav_be32_read(const uint8_t *p) {
    return ((uint32_t)p[0] << 24)
         | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)
         | ((uint32_t)p[3]);
}

uint64_t uav_be64_read(const uint8_t *p) {
    return ((uint64_t)uav_be32_read(p) << 32) | (uint64_t)uav_be32_read(p + 4);
}

void uav_be16_write(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

void uav_be32_write(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

void uav_be64_write(uint8_t *p, uint64_t v) {
    uav_be32_write(p, (uint32_t)(v >> 32));
    uav_be32_write(p + 4, (uint32_t)(v & 0xFFFFFFFFu));
}

static int hex_nibble(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

int uav_hex_decode(const char *hex, uint8_t *out, size_t expected_bytes) {
    size_t i;
    size_t len;
    if (!hex || !out) {
        return -1;
    }
    len = strlen(hex);
    if (len != expected_bytes * 2u) {
        return -1;
    }
    for (i = 0; i < expected_bytes; ++i) {
        int hi = hex_nibble(hex[i * 2u]);
        int lo = hex_nibble(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

void uav_hex_encode(const uint8_t *in, size_t len, char *out_hex) {
    static const char digits[] = "0123456789abcdef";
    size_t i;
    if (!in || !out_hex) {
        return;
    }
    for (i = 0; i < len; ++i) {
        out_hex[i * 2u]      = digits[(in[i] >> 4) & 0x0Fu];
        out_hex[i * 2u + 1u] = digits[in[i] & 0x0Fu];
    }
    out_hex[len * 2u] = '\0';
}

static void trim_ws(const char *src, char *dst, size_t cap) {
    size_t len;
    size_t start = 0;
    size_t end;
    if (!src || !dst || cap == 0) {
        if (dst && cap > 0) dst[0] = '\0';
        return;
    }
    len = strlen(src);
    while (start < len && isspace((unsigned char)src[start])) {
        ++start;
    }
    end = len;
    while (end > start && isspace((unsigned char)src[end - 1])) {
        --end;
    }
    len = end - start;
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(dst, src + start, len);
    dst[len] = '\0';
}

int uav_proto_derive_key(const char *password, const char *salt_hex, uint8_t out_key[32]) {
    char clean_salt[128];
    uint8_t salt[16];
    uav_sha256_ctx_t ctx;
    size_t pw_len;

    if (!password || !out_key) {
        return -1;
    }
    trim_ws(salt_hex ? salt_hex : "", clean_salt, sizeof(clean_salt));

    pw_len = strlen(password);
    if (clean_salt[0] == '\0' && pw_len == 64u) {
        if (uav_hex_decode(password, out_key, 32u) == 0) {
            return 0;
        }
    }

    if (uav_hex_decode(clean_salt, salt, 16u) != 0) {
        return -1;
    }

#ifdef UAV_USE_OPENSSL
    {
        size_t total = 16u + pw_len;
        uint8_t *buf = (uint8_t *)malloc(total);
        if (!buf) {
            return -1;
        }
        memcpy(buf, salt, 16u);
        if (pw_len > 0) {
            memcpy(buf + 16u, password, pw_len);
        }
        uav_sha256_once(buf, total, out_key);
        free(buf);
        (void)ctx;
    }
#else
    uav_sha256_init(&ctx);
    uav_sha256_update(&ctx, salt, 16u);
    if (pw_len > 0) {
        uav_sha256_update(&ctx, (const uint8_t *)password, pw_len);
    }
    uav_sha256_final(&ctx, out_key);
#endif
    return 0;
}

void uav_proto_auth_digest(const uint8_t nonce[16], const uint8_t key[32], uint8_t out_digest[32]) {
    uint8_t combined[48];
    memcpy(combined, nonce, 16u);
    memcpy(combined + 16u, key, 32u);
    uav_sha256_once(combined, sizeof(combined), out_digest);
}

int uav_proto_pack_header(uint8_t msg_type, uint32_t seq, uint32_t payload_len, uint8_t out[UAV_HEADER_SIZE]) {
    if (!out || payload_len > UAV_MAX_PAYLOAD) {
        return -1;
    }
    uav_be16_write(out, UAV_MAGIC);
    out[2] = UAV_PROTO_VERSION;
    out[3] = msg_type;
    uav_be32_write(out + 4, seq);
    uav_be32_write(out + 8, payload_len);
    return 0;
}

int uav_proto_unpack_header(const uint8_t in[UAV_HEADER_SIZE], uav_header_t *out_hdr) {
    uint16_t magic;
    uint8_t version;
    uint32_t payload_len;

    if (!in || !out_hdr) {
        return -1;
    }
    magic = uav_be16_read(in);
    version = in[2];
    payload_len = uav_be32_read(in + 8);

    if (magic != UAV_MAGIC) {
        return -UAV_ERR_BAD_MAGIC;
    }
    if (version != UAV_PROTO_VERSION) {
        return -UAV_ERR_BAD_VERSION;
    }
    if (payload_len > UAV_MAX_PAYLOAD) {
        return -UAV_ERR_PAYLOAD_BIG;
    }

    out_hdr->magic = magic;
    out_hdr->version = version;
    out_hdr->msg_type = in[3];
    out_hdr->seq = uav_be32_read(in + 4);
    out_hdr->payload_len = payload_len;
    return 0;
}

int uav_proto_pack_frame(
    uint8_t msg_type,
    uint32_t seq,
    const uint8_t *payload,
    uint32_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_total_len
) {
    if (!out_buf || payload_len > UAV_MAX_PAYLOAD || out_cap < (size_t)UAV_HEADER_SIZE + payload_len) {
        return -1;
    }
    if (payload_len > 0 && !payload) {
        return -1;
    }
    if (uav_proto_pack_header(msg_type, seq, payload_len, out_buf) != 0) {
        return -1;
    }
    if (payload_len > 0) {
        memcpy(out_buf + UAV_HEADER_SIZE, payload, payload_len);
    }
    if (out_total_len) {
        *out_total_len = (size_t)UAV_HEADER_SIZE + payload_len;
    }
    return 0;
}

int uav_proto_pack_auth_req(
    uint8_t role,
    const char *device_id,
    const uint8_t digest[32],
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
) {
    size_t id_len;
    size_t i;
    size_t total;

    if (!device_id || !digest || !out_buf) {
        return -1;
    }
    if (role != UAV_ROLE_UAV && role != UAV_ROLE_USER) {
        return -1;
    }
    id_len = strlen(device_id);
    if (id_len < 1u || id_len > 31u) {
        return -1;
    }
    for (i = 0; i < id_len; ++i) {
        if ((unsigned char)device_id[i] > 0x7Fu) {
            return -1;
        }
    }
    total = 34u + id_len;
    if (out_cap < total) {
        return -1;
    }
    out_buf[0] = role;
    out_buf[1] = (uint8_t)id_len;
    memcpy(out_buf + 2, device_id, id_len);
    memcpy(out_buf + 2 + id_len, digest, 32u);
    if (out_len) {
        *out_len = total;
    }
    return 0;
}

int uav_proto_unpack_auth_res(
    const uint8_t *buf,
    size_t len,
    uint16_t *out_status,
    uint8_t out_token[16],
    char out_token_hex[33]
) {
    uint16_t status;
    if (!buf || len < 2u || !out_status) {
        return -1;
    }
    status = uav_be16_read(buf);
    *out_status = status;

    if (status == UAV_OK) {
        if (len != 18u) {
            return -1;
        }
        if (out_token) {
            memcpy(out_token, buf + 2, 16u);
        }
        if (out_token_hex) {
            uav_hex_encode(buf + 2, 16u, out_token_hex);
        }
        return 0;
    }

    if (len != 2u && len != 18u) {
        return -1;
    }
    if (out_token) {
        memset(out_token, 0, 16u);
    }
    if (out_token_hex) {
        out_token_hex[0] = '\0';
    }
    return 0;
}

static int valid_coord(int32_t lat_e7, int32_t lon_e7, int32_t alt_cm) {
    if (lat_e7 < -900000000 || lat_e7 > 900000000) return 0;
    if (lon_e7 < -1800000000 || lon_e7 > 1800000000) return 0;
    if (alt_cm < 0 || alt_cm > 1000000) return 0;
    return 1;
}

int uav_proto_pack_goto(
    int32_t lat_e7,
    int32_t lon_e7,
    int32_t alt_cm,
    uint8_t out[UAV_CMD_GOTO_SIZE]
) {
    if (!out || !valid_coord(lat_e7, lon_e7, alt_cm)) {
        return -1;
    }
    uav_be32_write(out,     (uint32_t)lat_e7);
    uav_be32_write(out + 4, (uint32_t)lon_e7);
    uav_be32_write(out + 8, (uint32_t)alt_cm);
    return 0;
}

int uav_proto_pack_waypoints(
    const uav_waypoint_t *items,
    uint16_t count,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
) {
    size_t needed;
    uint16_t i;
    if (!items || !out_buf || count < 1u || count > UAV_MAX_WAYPOINTS) {
        return -1;
    }
    needed = 2u + (size_t)count * UAV_WAYPOINT_SIZE;
    if (out_cap < needed) {
        return -1;
    }
    uav_be16_write(out_buf, count);
    for (i = 0; i < count; ++i) {
        uint8_t *p = out_buf + 2u + (size_t)i * UAV_WAYPOINT_SIZE;
        if (!valid_coord(items[i].lat_e7, items[i].lon_e7, items[i].alt_cm)) {
            return -1;
        }
        if (items[i].action > 5u || items[i].radius_cm == 0u) {
            return -1;
        }
        uav_be32_write(p,      (uint32_t)items[i].lat_e7);
        uav_be32_write(p + 4,  (uint32_t)items[i].lon_e7);
        uav_be32_write(p + 8,  (uint32_t)items[i].alt_cm);
        uav_be16_write(p + 12, items[i].hold_ms);
        uav_be16_write(p + 14, items[i].action);
        uav_be32_write(p + 16, items[i].radius_cm);
    }
    if (out_len) {
        *out_len = needed;
    }
    return 0;
}

int uav_proto_pack_set_mode(uint8_t mode, uint8_t out[1]) {
    if (!out || mode > UAV_SET_MODE_MANUAL) {
        return -1;
    }
    out[0] = mode;
    return 0;
}

int uav_proto_pack_subscribe(uint32_t uav_id, uint8_t rate_hz, uint8_t out[UAV_SUBSCRIBE_SIZE]) {
    if (!out || rate_hz > 20u) {
        return -1;
    }
    uav_be32_write(out, uav_id);
    out[4] = rate_hz;
    return 0;
}

int uav_proto_pack_get_history(
    uint64_t from_ms,
    uint64_t to_ms,
    uint32_t max_samples,
    uint8_t out[UAV_GET_HISTORY_SIZE]
) {
    if (!out || from_ms > to_ms || max_samples == 0u) {
        return -1;
    }
    uav_be64_write(out,      from_ms);
    uav_be64_write(out + 8,  to_ms);
    uav_be32_write(out + 16, max_samples);
    return 0;
}

int uav_proto_pack_telemetry(const uav_telemetry_t *t, uint8_t out[UAV_TELEMETRY_SIZE]) {
    if (!t || !out) {
        return -1;
    }
    uav_be64_write(out + 0,  t->timestamp_ms);
    uav_be32_write(out + 8,  (uint32_t)t->lat_e7);
    uav_be32_write(out + 12, (uint32_t)t->lon_e7);
    uav_be32_write(out + 16, (uint32_t)t->alt_cm);
    uav_be16_write(out + 20, (uint16_t)t->roll_cdeg);
    uav_be16_write(out + 22, (uint16_t)t->pitch_cdeg);
    uav_be16_write(out + 24, t->yaw_cdeg);
    uav_be16_write(out + 26, t->heading_cdeg);
    uav_be16_write(out + 28, t->ground_speed_cm_s);
    uav_be16_write(out + 30, t->battery_mv);
    out[32] = t->flight_mode;
    out[33] = t->flags;
    out[34] = t->satellites;
    out[35] = (uint8_t)t->rssi;
    uav_be16_write(out + 36, (uint16_t)t->temp_cdeg);
    uav_be16_write(out + 38, t->humidity_cpct);
    uav_be16_write(out + 40, t->pressure_x10hpa);
    uav_be16_write(out + 42, t->pm25_ugm3);
    uav_be16_write(out + 44, t->wind_cm_s);
    memcpy(out + 46, t->reserved, 6u);
    return 0;
}

int uav_proto_unpack_telemetry(const uint8_t in[UAV_TELEMETRY_SIZE], uav_telemetry_t *out_t) {
    if (!in || !out_t) {
        return -1;
    }
    memset(out_t, 0, sizeof(*out_t));
    out_t->timestamp_ms      = uav_be64_read(in + 0);
    out_t->lat_e7            = (int32_t)uav_be32_read(in + 8);
    out_t->lon_e7            = (int32_t)uav_be32_read(in + 12);
    out_t->alt_cm            = (int32_t)uav_be32_read(in + 16);
    out_t->roll_cdeg         = (int16_t)uav_be16_read(in + 20);
    out_t->pitch_cdeg        = (int16_t)uav_be16_read(in + 22);
    out_t->yaw_cdeg          = uav_be16_read(in + 24);
    out_t->heading_cdeg      = uav_be16_read(in + 26);
    out_t->ground_speed_cm_s = uav_be16_read(in + 28);
    out_t->battery_mv        = uav_be16_read(in + 30);
    out_t->flight_mode       = in[32];
    out_t->flags             = in[33];
    out_t->satellites        = in[34];
    out_t->rssi              = (int8_t)in[35];
    out_t->temp_cdeg         = (int16_t)uav_be16_read(in + 36);
    out_t->humidity_cpct     = uav_be16_read(in + 38);
    out_t->pressure_x10hpa   = uav_be16_read(in + 40);
    out_t->pm25_ugm3         = uav_be16_read(in + 42);
    out_t->wind_cm_s         = uav_be16_read(in + 44);
    memcpy(out_t->reserved, in + 46, 6u);
    return 0;
}

int uav_proto_unpack_cmd_ack(const uint8_t *buf, size_t len, uav_cmd_ack_t *out_ack) {
    if (!buf || !out_ack || len != UAV_CMD_ACK_SIZE) {
        return -1;
    }
    memset(out_ack, 0, sizeof(*out_ack));
    out_ack->status = uav_be16_read(buf);
    out_ack->cmd_type = buf[2];
    out_ack->cmd_seq = uav_be32_read(buf + 3);
    return 0;
}

int uav_proto_unpack_status_res(const uint8_t *buf, size_t len, uav_status_res_t *out_st) {
    if (!buf || !out_st || len != UAV_STATUS_RES_SIZE) {
        return -1;
    }
    memset(out_st, 0, sizeof(*out_st));
    out_st->status = uav_be16_read(buf);
    if (uav_proto_unpack_telemetry(buf + 2, &out_st->telemetry) != 0) {
        return -1;
    }
    out_st->mode = buf[54];
    return 0;
}

int uav_proto_unpack_history_res(
    const uint8_t *buf,
    size_t len,
    uint16_t *out_status,
    uint16_t *out_count,
    uav_telemetry_t *out_samples,
    size_t samples_cap
) {
    uint16_t count;
    size_t expected;
    uint16_t i;

    if (!buf || len < 4u || !out_status || !out_count) {
        return -1;
    }
    *out_status = uav_be16_read(buf);
    count = uav_be16_read(buf + 2);
    expected = 4u + (size_t)count * UAV_TELEMETRY_SIZE;
    if (len != expected) {
        return -1;
    }
    *out_count = count;
    if (count > 0u) {
        if (!out_samples || samples_cap < count) {
            return -1;
        }
        for (i = 0; i < count; ++i) {
            uav_proto_unpack_telemetry(buf + 4u + (size_t)i * UAV_TELEMETRY_SIZE, &out_samples[i]);
        }
    }
    return 0;
}

int uav_proto_unpack_event(const uint8_t *buf, size_t len, uav_event_t *out_ev) {
    uint8_t msg_len;
    if (!buf || !out_ev || len < 11u) {
        return -1;
    }
    memset(out_ev, 0, sizeof(*out_ev));
    out_ev->event_code = uav_be16_read(buf);
    out_ev->timestamp_ms = uav_be64_read(buf + 2);
    msg_len = buf[10];
    if (len != 11u + (size_t)msg_len) {
        return -1;
    }
    if (msg_len > 0u) {
        memcpy(out_ev->message, buf + 11, msg_len);
    }
    out_ev->message[msg_len] = '\0';
    return 0;
}

int uav_proto_unpack_error(const uint8_t *buf, size_t len, uav_error_msg_t *out_err) {
    uint8_t msg_len;
    if (!buf || !out_err || len < 3u) {
        return -1;
    }
    memset(out_err, 0, sizeof(*out_err));
    out_err->status = uav_be16_read(buf);
    msg_len = buf[2];
    if (len != 3u + (size_t)msg_len) {
        return -1;
    }
    if (msg_len > 0u) {
        memcpy(out_err->message, buf + 3, msg_len);
    }
    out_err->message[msg_len] = '\0';
    return 0;
}

int uav_proto_battery_percent(uint16_t battery_mv) {
    double pct;
    if (battery_mv == 0u) {
        return 0;
    }
    if (battery_mv < 5000u) {
        pct = ((double)battery_mv - 3300.0) / 9.0;
    } else {
        pct = ((double)battery_mv - 10500.0) / 21.0;
    }
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    return (int)llround(pct);
}

const char *uav_proto_error_label_vi(uint16_t code) {
    static char buf[32];
    switch (code) {
        case UAV_OK:                 return "OK (Thành công)";
        case UAV_ERR_AUTH:           return "ERR_AUTH (Sai tài khoản/mật khẩu hoặc UAV đã tồn tại)";
        case UAV_ERR_NOT_AUTH:       return "ERR_NOT_AUTH (Chưa xác thực)";
        case UAV_ERR_UNAUTHORIZED:   return "ERR_UNAUTHORIZED (Sai quyền/Role)";
        case UAV_ERR_BAD_MAGIC:      return "ERR_BAD_MAGIC (Sai chữ ký 0xBEEF)";
        case UAV_ERR_BAD_VERSION:    return "ERR_BAD_VERSION (Sai phiên bản giao thức)";
        case UAV_ERR_PAYLOAD_BIG:    return "ERR_PAYLOAD_TOO_BIG (Payload vượt 65535B)";
        case UAV_ERR_BAD_FRAME:      return "ERR_BAD_FRAME (Khung tin sai định dạng)";
        case UAV_ERR_UNKNOWN_TYPE:   return "ERR_UNKNOWN_TYPE (Mã lệnh không hỗ trợ)";
        case UAV_ERR_WAYPOINT_COUNT: return "ERR_WAYPOINT_COUNT (Số điểm Waypoint phải 1..50)";
        case UAV_ERR_INVALID_COORD:  return "ERR_INVALID_COORD (Tọa độ/độ cao ngoài miền hợp lệ)";
        case UAV_ERR_UAV_OFFLINE:    return "ERR_UAV_OFFLINE (UAV chưa kết nối/mất kết nối)";
        case UAV_ERR_BUSY:           return "ERR_BUSY (UAV bận / đang AUTO-RTL / hết hạn ACK)";
        case UAV_ERR_INTERNAL:       return "ERR_INTERNAL (Lỗi nội bộ Server)";
        default:
            snprintf(buf, sizeof(buf), "ERR(%u)", (unsigned)code);
            return buf;
    }
}

const char *uav_proto_flight_mode_label_vi(uint8_t mode) {
    static char buf[32];
    switch (mode) {
        case UAV_MODE_DISARMED: return "0: DISARMED (Chưa ARM động cơ)";
        case UAV_MODE_AUTO:     return "1: AUTO (Bay tự động / Mission)";
        case UAV_MODE_HOLD:     return "2: HOLD (Giữ vị trí / Sẵn sàng)";
        case UAV_MODE_RTL:      return "3: RTL (Đang bay về trạm gốc)";
        case UAV_MODE_LAND:     return "4: LAND (Đang hạ cánh)";
        case UAV_MODE_MANUAL:   return "5: MANUAL (Điều khiển thủ công)";
        case UAV_MODE_LANDED:   return "6: LANDED (Đã hạ cánh)";
        default:
            snprintf(buf, sizeof(buf), "%u: UNKNOWN", (unsigned)mode);
            return buf;
    }
}

const char *uav_proto_event_label_vi(uint16_t code) {
    static char buf[32];
    switch (code) {
        case UAV_EVENT_UAV_OFFLINE:     return "UAV_OFFLINE (UAV mất kết nối)";
        case UAV_EVENT_UAV_ONLINE:      return "UAV_ONLINE (UAV đã trực tuyến)";
        case UAV_EVENT_LOW_BATTERY:     return "LOW_BATTERY (Cảnh báo pin yếu)";
        case UAV_EVENT_RTL_ACTIVE:      return "RTL_ACTIVE (Kích hoạt Safe RTL)";
        case UAV_EVENT_TELEMETRY_STALE: return "TELEMETRY_STALE (Mất tín hiệu Telemetry)";
        default:
            snprintf(buf, sizeof(buf), "EVENT(%u)", (unsigned)code);
            return buf;
    }
}

const char *uav_proto_opcode_name(uint8_t opcode) {
    static char buf[16];
    switch (opcode) {
        case UAV_OP_AUTH_CHALLENGE: return "AUTH_CHALLENGE";
        case UAV_OP_AUTH_REQ:       return "AUTH_REQ";
        case UAV_OP_AUTH_RES:       return "AUTH_RES";
        case UAV_OP_CMD_TAKEOFF:    return "CMD_TAKEOFF";
        case UAV_OP_CMD_LAND:       return "CMD_LAND";
        case UAV_OP_CMD_RTL:        return "CMD_RTL";
        case UAV_OP_CMD_GOTO:       return "CMD_GOTO";
        case UAV_OP_CMD_ARM:        return "CMD_ARM";
        case UAV_OP_CMD_WAYPOINT:   return "CMD_WAYPOINT";
        case UAV_OP_CMD_SET_MODE:   return "CMD_SET_MODE";
        case UAV_OP_CMD_ACK:        return "CMD_ACK";
        case UAV_OP_CMD_CALIB:      return "CMD_CALIB";
        case UAV_OP_TELEMETRY:      return "TELEMETRY";
        case UAV_OP_TELEMETRY_PUSH: return "TELEMETRY_PUSH";
        case UAV_OP_SUBSCRIBE:      return "SUBSCRIBE";
        case UAV_OP_UNSUBSCRIBE:    return "UNSUBSCRIBE";
        case UAV_OP_PING:           return "PING";
        case UAV_OP_PONG:           return "PONG";
        case UAV_OP_GET_STATUS:     return "GET_STATUS";
        case UAV_OP_STATUS_RES:     return "STATUS_RES";
        case UAV_OP_GET_HISTORY:    return "GET_HISTORY";
        case UAV_OP_HISTORY_RES:    return "HISTORY_RES";
        case UAV_OP_EVENT:          return "EVENT";
        case UAV_OP_ERROR:          return "ERROR";
        default:
            snprintf(buf, sizeof(buf), "0x%02X", (unsigned)opcode);
            return buf;
    }
}

const char *uav_proto_default_salt_hex(void) {
    return UAV_DEFAULT_SALT_HEX;
}

int uav_send_all(uav_sock_t sock, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = uav_sock_send_bytes(sock, buf + sent, len - sent);
        if (n <= 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

int uav_recv_exact(uav_sock_t sock, uint8_t *buf, size_t len) {
    size_t recvd = 0;
    while (recvd < len) {
        int n = uav_sock_recv_bytes(sock, buf + recvd, len - recvd);
        if (n == 0) {
            return -1; /* EOF */
        }
        if (n < 0) {
            return -2; /* Socket error */
        }
        recvd += (size_t)n;
    }
    return 0;
}

int uav_recv_frame(
    uav_sock_t sock,
    uav_header_t *out_hdr,
    uint8_t *payload_buf,
    size_t payload_cap,
    char *err_buf,
    size_t err_cap
) {
    uint8_t hdr_raw[UAV_HEADER_SIZE];
    int rc;

    if (!out_hdr || !payload_buf) {
        return -1;
    }
    rc = uav_recv_exact(sock, hdr_raw, UAV_HEADER_SIZE);
    if (rc != 0) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Ket noi TCP da bi dong boi Server");
        }
        return -1;
    }

    rc = uav_proto_unpack_header(hdr_raw, out_hdr);
    if (rc != 0) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Khung header khong hop le (%s)",
                     uav_proto_error_label_vi((uint16_t)(-rc)));
        }
        return -1;
    }

    if (out_hdr->payload_len > payload_cap) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Payload vuot bo dem (%u bytes)", (unsigned)out_hdr->payload_len);
        }
        return -1;
    }

    if (out_hdr->payload_len > 0u) {
        rc = uav_recv_exact(sock, payload_buf, out_hdr->payload_len);
        if (rc != 0) {
            if (err_buf && err_cap > 0) {
                snprintf(err_buf, err_cap, "Dut ket noi giua chung khi dang doc payload");
            }
            return -1;
        }
    }

    return 0;
}
