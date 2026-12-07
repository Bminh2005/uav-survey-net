#ifndef CONFIG_H
#define CONFIG_H

#define PROTO_MAGIC 0xBEEF
#define PROTO_VERSION 0x01
#define FRAME_HDR_LEN 12
#define MAX_PAYLOAD 65535
#define IN_CAP 8192

#define TELEMETRY_PAYLOAD_LEN 52 /* doc ghi 52, layout field = 50 -> pad 2 reserved */

#define TELEMETRY_HZ 20
#define TELEMETRY_PERIOD_MS (1000 / TELEMETRY_HZ)

#define PING_INTERVAL_MS 1000
#define WATCHDOG_TIMEOUT_MS 3000

#define NONCE_LEN 16
#define DIGEST_LEN 32
#define SESSION_TOKEN_LEN 16

/* Message types (đề 11) */
#define MT_AUTH_CHALLENGE 0x01
#define MT_AUTH_REQ 0x02
#define MT_AUTH_RES 0x03
#define MT_CMD_TAKEOFF 0x10
#define MT_CMD_LAND 0x11
#define MT_CMD_RTL 0x12
#define MT_CMD_GOTO 0x13
#define MT_CMD_ARM 0x14
#define MT_CMD_WAYPOINT 0x15
#define MT_CMD_SET_MODE 0x16
#define MT_CMD_ACK 0x17
#define MT_TELEMETRY 0x20
#define MT_TELEMETRY_PUSH 0x21
#define MT_SUBSCRIBE 0x22
#define MT_UNSUBSCRIBE 0x23
#define MT_PING 0x30
#define MT_PONG 0x31
#define MT_EVENT 0x50
#define MT_ERROR 0x7F

#define ROLE_UAV 1
#define ROLE_USER 2

/* Flight mode nội bộ */
#define FM_AUTO 0
#define FM_HOLD 1
#define FM_MANUAL 2

#endif