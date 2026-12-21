#ifndef PROTOCOL_H
#define PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
#define HEADER_SIZE 12u
#define MAX_PAYLOAD 65535u
#define TELEMETRY_SIZE 52u
#define MAX_WAYPOINTS_V1 50u
enum {
    AUTH_CHALLENGE = 1,
    AUTH_REQ = 2,
    AUTH_RES = 3,
    CMD_TAKEOFF = 0x10,
    CMD_LAND,
    CMD_RTL,
    CMD_GOTO,
    CMD_ARM,
    CMD_WAYPOINT,
    CMD_SET_MODE,
    CMD_ACK,
    CMD_CALIB = 0x18,
    TELEMETRY = 0x20,
    TELEMETRY_PUSH,
    SUBSCRIBE,
    UNSUBSCRIBE,
    PING = 0x30,
    PONG,
    GET_STATUS = 0x40,
    STATUS_RES,
    GET_HISTORY,
    HISTORY_RES,
    EVENT = 0x50,
    BRANCH_MESSAGE = 0x60, /* USER-only: branch (1=real,2=sim), opcode, original payload */
    ROUTED_COMMAND = 0x61, /* USER-only: target (real=1 or sim=2), opcode, payload */
    LIST_UAVS = 0x62, /* USER: list registered UAV IDs and source numbers. */
    UAV_COMMAND = 0x63, /* USER: ID length, ID bytes, opcode, original payload. */
    ERROR_MSG = 0x7f
};
enum {
    OK,
    ERR_AUTH,
    ERR_NOT_AUTH,
    ERR_UNAUTHORIZED,
    ERR_BAD_MAGIC,
    ERR_BAD_VERSION,
    ERR_PAYLOAD_TOO_BIG,
    ERR_BAD_FRAME,
    ERR_UNKNOWN_TYPE,
    ERR_WAYPOINT_COUNT,
    ERR_INVALID_COORD,
    ERR_UAV_OFFLINE,
    ERR_BUSY,
    ERR_INTERNAL
};
uint16_t get_u16(const uint8_t *p);
uint32_t get_u32(const uint8_t *p);
uint64_t get_u64(const uint8_t *p);
void put_u16(uint8_t *p, uint16_t v);
void put_u32(uint8_t *p, uint32_t v);
void put_u64(uint8_t *p, uint64_t v);
void frame_pack(uint8_t *p, uint8_t type, uint32_t seq, uint32_t len);
int frame_validate(const uint8_t *p);
int sha256(const uint8_t *data, size_t len, uint8_t out[32]);
int random_bytes(uint8_t *p, size_t n);
#endif
