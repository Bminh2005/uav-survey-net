#ifndef UAV_PROTOCOL_H
#define UAV_PROTOCOL_H

#include "platform.h"

#include <stddef.h>
#include <stdint.h>

#define UAV_MAGIC             0xBEEFu
#define UAV_PROTO_VERSION     0x01u
#define UAV_HEADER_SIZE       12u
#define UAV_MAX_PAYLOAD       65535u
#define UAV_MAX_WAYPOINTS     50u
#define UAV_TELEMETRY_SIZE    52u
#define UAV_WAYPOINT_SIZE     20u
#define UAV_CMD_GOTO_SIZE     12u
#define UAV_CMD_ACK_SIZE      7u
#define UAV_SUBSCRIBE_SIZE    5u
#define UAV_STATUS_RES_SIZE   55u
#define UAV_GET_HISTORY_SIZE  20u
#define UAV_DEFAULT_SALT_HEX  "00112233445566778899aabbccddeeff"

typedef enum {
    UAV_OP_AUTH_CHALLENGE = 0x01,
    UAV_OP_AUTH_REQ       = 0x02,
    UAV_OP_AUTH_RES       = 0x03,

    UAV_OP_CMD_TAKEOFF    = 0x10,
    UAV_OP_CMD_LAND       = 0x11,
    UAV_OP_CMD_RTL        = 0x12,
    UAV_OP_CMD_GOTO       = 0x13,
    UAV_OP_CMD_ARM        = 0x14,
    UAV_OP_CMD_WAYPOINT   = 0x15,
    UAV_OP_CMD_SET_MODE   = 0x16,
    UAV_OP_CMD_ACK        = 0x17,
    UAV_OP_CMD_CALIB      = 0x18,

    UAV_OP_TELEMETRY      = 0x20,
    UAV_OP_TELEMETRY_PUSH = 0x21,
    UAV_OP_SUBSCRIBE      = 0x22,
    UAV_OP_UNSUBSCRIBE    = 0x23,

    UAV_OP_PING           = 0x30,
    UAV_OP_PONG           = 0x31,

    UAV_OP_GET_STATUS     = 0x40,
    UAV_OP_STATUS_RES     = 0x41,
    UAV_OP_GET_HISTORY    = 0x42,
    UAV_OP_HISTORY_RES    = 0x43,

    UAV_OP_EVENT          = 0x50,
    UAV_OP_BRANCH_MESSAGE = 0x60,
    UAV_OP_ROUTED_COMMAND = 0x61,
    UAV_OP_ERROR          = 0x7F
} uav_opcode_t;

typedef enum {
    UAV_OK                 = 0,
    UAV_ERR_AUTH           = 1,
    UAV_ERR_NOT_AUTH       = 2,
    UAV_ERR_UNAUTHORIZED   = 3,
    UAV_ERR_BAD_MAGIC      = 4,
    UAV_ERR_BAD_VERSION    = 5,
    UAV_ERR_PAYLOAD_BIG    = 6,
    UAV_ERR_BAD_FRAME      = 7,
    UAV_ERR_UNKNOWN_TYPE   = 8,
    UAV_ERR_WAYPOINT_COUNT = 9,
    UAV_ERR_INVALID_COORD  = 10,
    UAV_ERR_UAV_OFFLINE    = 11,
    UAV_ERR_BUSY           = 12,
    UAV_ERR_INTERNAL       = 13
} uav_error_t;

typedef enum {
    UAV_ROLE_UAV  = 1,
    UAV_ROLE_USER = 2
} uav_role_t;

typedef enum {
    UAV_SET_MODE_AUTO   = 0,
    UAV_SET_MODE_HOLD   = 1,
    UAV_SET_MODE_MANUAL = 2
} uav_set_mode_t;

typedef enum {
    UAV_MODE_DISARMED = 0,
    UAV_MODE_AUTO     = 1,
    UAV_MODE_HOLD     = 2,
    UAV_MODE_RTL      = 3,
    UAV_MODE_LAND     = 4,
    UAV_MODE_MANUAL   = 5,
    UAV_MODE_LANDED   = 6
} uav_flight_mode_t;

typedef enum {
    UAV_FLAG_NONE        = 0x00,
    UAV_FLAG_ARMED       = 0x01,
    UAV_FLAG_GPS_FIX     = 0x02,
    UAV_FLAG_RTL_ACTIVE  = 0x04,
    UAV_FLAG_LOW_BATTERY = 0x08
} uav_telem_flags_t;

typedef enum {
    UAV_EVENT_UAV_OFFLINE     = 1,
    UAV_EVENT_UAV_ONLINE      = 2,
    UAV_EVENT_LOW_BATTERY     = 3,
    UAV_EVENT_RTL_ACTIVE      = 4,
    UAV_EVENT_TELEMETRY_STALE = 5
} uav_event_code_t;

typedef struct {
    uint32_t seq;
    uint32_t payload_len;
    uint16_t magic;
    uint8_t  version;
    uint8_t  msg_type;
} uav_header_t;

typedef struct {
    uint64_t timestamp_ms;
    int32_t  lat_e7;
    int32_t  lon_e7;
    int32_t  alt_cm;
    int16_t  roll_cdeg;
    int16_t  pitch_cdeg;
    uint16_t yaw_cdeg;
    uint16_t heading_cdeg;
    uint16_t ground_speed_cm_s;
    uint16_t battery_mv;
    int16_t  temp_cdeg;
    uint16_t humidity_cpct;
    uint16_t pressure_x10hpa;
    uint16_t pm25_ugm3;
    uint16_t wind_cm_s;
    uint8_t  flight_mode;
    uint8_t  flags;
    uint8_t  satellites;
    int8_t   rssi;
    uint8_t  reserved[6]; /* [0..1]=x_cm i16, [2..3]=y_cm i16 khi flags bit4; [4..5]=0 */
    uint8_t  _pad[4];
} uav_telemetry_t;

typedef struct {
    int32_t  lat_e7;
    int32_t  lon_e7;
    int32_t  alt_cm;
    uint32_t radius_cm;
    uint16_t hold_ms;
    uint16_t action;
} uav_waypoint_t;

typedef struct {
    uint32_t cmd_seq;
    uint16_t status;
    uint8_t  cmd_type;
    uint8_t  _pad;
} uav_cmd_ack_t;

typedef struct {
    uav_telemetry_t telemetry;
    uint16_t status;
    uint8_t  mode;
    uint8_t  _pad[5];
} uav_status_res_t;

typedef struct {
    uint64_t timestamp_ms;
    uint16_t event_code;
    uint8_t  _pad[6];
    char     message[256];
} uav_event_t;

typedef struct {
    uint16_t status;
    char     message[256];
} uav_error_msg_t;

/* Big-Endian wire primitives */
UAV_API uint16_t uav_be16_read(const uint8_t *p);
UAV_API uint32_t uav_be32_read(const uint8_t *p);
UAV_API uint64_t uav_be64_read(const uint8_t *p);
UAV_API void     uav_be16_write(uint8_t *p, uint16_t v);
UAV_API void     uav_be32_write(uint8_t *p, uint32_t v);
UAV_API void     uav_be64_write(uint8_t *p, uint64_t v);

/* Hex & Auth helpers */
UAV_API int  uav_hex_decode(const char *hex, uint8_t *out, size_t expected_bytes);
UAV_API void uav_hex_encode(const uint8_t *in, size_t len, char *out_hex);
UAV_API int  uav_proto_derive_key(const char *password, const char *salt_hex, uint8_t out_key[32]);
UAV_API void uav_proto_auth_digest(const uint8_t nonce[16], const uint8_t key[32], uint8_t out_digest[32]);

/* Framing */
UAV_API int uav_proto_pack_header(uint8_t msg_type, uint32_t seq, uint32_t payload_len, uint8_t out[UAV_HEADER_SIZE]);
UAV_API int uav_proto_unpack_header(const uint8_t in[UAV_HEADER_SIZE], uav_header_t *out_hdr);
UAV_API int uav_proto_pack_frame(
    uint8_t msg_type,
    uint32_t seq,
    const uint8_t *payload,
    uint32_t payload_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_total_len
);

/* Payload pack/unpack */
UAV_API int uav_proto_pack_auth_req(
    uint8_t role,
    const char *device_id,
    const uint8_t digest[32],
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);
UAV_API int uav_proto_unpack_auth_res(
    const uint8_t *buf,
    size_t len,
    uint16_t *out_status,
    uint8_t out_token[16],
    char out_token_hex[33]
);
UAV_API int uav_proto_pack_goto(
    int32_t lat_e7,
    int32_t lon_e7,
    int32_t alt_cm,
    uint8_t out[UAV_CMD_GOTO_SIZE]
);
UAV_API int uav_proto_pack_waypoints(
    const uav_waypoint_t *items,
    uint16_t count,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len
);
UAV_API int uav_proto_pack_set_mode(uint8_t mode, uint8_t out[1]);
UAV_API int uav_proto_pack_subscribe(uint32_t uav_id, uint8_t rate_hz, uint8_t out[UAV_SUBSCRIBE_SIZE]);
UAV_API int uav_proto_pack_get_history(
    uint64_t from_ms,
    uint64_t to_ms,
    uint32_t max_samples,
    uint8_t out[UAV_GET_HISTORY_SIZE]
);

UAV_API int uav_proto_pack_telemetry(const uav_telemetry_t *t, uint8_t out[UAV_TELEMETRY_SIZE]);
UAV_API int uav_proto_unpack_telemetry(const uint8_t in[UAV_TELEMETRY_SIZE], uav_telemetry_t *out_t);
UAV_API int uav_proto_unpack_cmd_ack(const uint8_t *buf, size_t len, uav_cmd_ack_t *out_ack);
UAV_API int uav_proto_unpack_status_res(const uint8_t *buf, size_t len, uav_status_res_t *out_st);
UAV_API int uav_proto_unpack_history_res(
    const uint8_t *buf,
    size_t len,
    uint16_t *out_status,
    uint16_t *out_count,
    uav_telemetry_t *out_samples,
    size_t samples_cap
);
UAV_API int uav_proto_unpack_event(const uint8_t *buf, size_t len, uav_event_t *out_ev);
UAV_API int uav_proto_unpack_error(const uint8_t *buf, size_t len, uav_error_msg_t *out_err);

/* Protocol semantics & labels */
UAV_API int         uav_proto_battery_percent(uint16_t battery_mv);
UAV_API const char *uav_proto_error_label_vi(uint16_t code);
UAV_API const char *uav_proto_flight_mode_label_vi(uint8_t mode);
UAV_API const char *uav_proto_event_label_vi(uint16_t code);
UAV_API const char *uav_proto_opcode_name(uint8_t opcode);
UAV_API const char *uav_proto_default_salt_hex(void);

/* TCP framed I/O */
int uav_send_all(uav_sock_t sock, const uint8_t *buf, size_t len);
int uav_recv_exact(uav_sock_t sock, uint8_t *buf, size_t len);
int uav_recv_frame(
    uav_sock_t sock,
    uav_header_t *out_hdr,
    uint8_t *payload_buf,
    size_t payload_cap,
    char *err_buf,
    size_t err_cap
);

#endif /* UAV_PROTOCOL_H */
