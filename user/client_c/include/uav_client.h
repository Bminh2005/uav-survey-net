#ifndef UAV_CLIENT_H
#define UAV_CLIENT_H

#include "uav_protocol.h"

#include <stdint.h>

typedef struct uav_client uav_client_t;

typedef struct {
    const char *server_ip;
    const char *device_id;
    const char *password;
    const char *salt_hex;
    uint32_t    uav_id;
    uint32_t    connect_timeout_ms;
    uint32_t    telemetry_timeout_ms;
    uint16_t    tcp_port;
    uint8_t     rate_hz;
    uint8_t     _pad;
} uav_client_config_t;

typedef struct {
    void *user_data;
    void (*on_auth_result)(void *ud, int success, const char *message, const char *token_hex);
    void (*on_connection_closed)(void *ud, const char *reason);
    void (*on_telemetry)(void *ud, const uav_telemetry_t *telem);
    void (*on_telemetry_timeout)(void *ud, int timed_out);
    void (*on_cmd_ack)(void *ud, const uav_cmd_ack_t *ack);
    void (*on_status)(void *ud, const uav_status_res_t *status);
    void (*on_history)(void *ud, uint16_t status, const uav_telemetry_t *samples, uint32_t count);
    void (*on_event)(void *ud, const uav_event_t *ev);
    void (*on_error)(void *ud, const uav_error_msg_t *err);
    void (*on_command_sent)(void *ud, const char *desc);
    void (*on_log)(void *ud, const char *msg);
    /* Opt in to SUBSCRIBE id=0: source 1=ESP32, 2=PX4; inner payload remains v1. */
    void (*on_branch_message)(void *ud, uint8_t branch, uint8_t type,
                              const uint8_t *payload, uint32_t size);
} uav_client_callbacks_t;

typedef struct {
    uint32_t telemetry_size;
    uint32_t waypoint_size;
    uint32_t cmd_ack_size;
    uint32_t status_res_size;
    uint32_t event_size;
    uint32_t error_msg_size;
    uint32_t config_size;
    uint32_t callbacks_size;
} uav_abi_sizes_t;

UAV_API void         uav_client_get_abi_sizes(uav_abi_sizes_t *out_sizes);

UAV_API uav_client_t *uav_client_create(
                          const uav_client_config_t *cfg,
                          const uav_client_callbacks_t *cbs
                      );
UAV_API int           uav_client_start(uav_client_t *client);
UAV_API void          uav_client_stop(uav_client_t *client);
UAV_API int           uav_client_wait(uav_client_t *client, uint32_t timeout_ms);
UAV_API int           uav_client_is_running(uav_client_t *client);
UAV_API void          uav_client_destroy(uav_client_t *client);

/* Explicit per-command routing: targets 1=real, 2=simulation, 3=both.
 * This envelope is removed by the server; firmware wire format is unchanged. */
UAV_API uint32_t uav_client_send_targeted(uav_client_t *client, uint8_t targets,
                                         uint8_t type, const uint8_t *payload, uint32_t size);

/* Thread-safe command APIs (tra ve seq > 0 khi thanh cong, 0 neu loi) */
UAV_API uint32_t uav_client_send_arm(uav_client_t *client);
UAV_API uint32_t uav_client_send_takeoff(uav_client_t *client);
UAV_API uint32_t uav_client_send_land(uav_client_t *client);
UAV_API uint32_t uav_client_send_rtl(uav_client_t *client);
UAV_API uint32_t uav_client_send_goto(
                     uav_client_t *client,
                     int32_t lat_e7,
                     int32_t lon_e7,
                     int32_t alt_cm
                 );
UAV_API uint32_t uav_client_send_waypoints(
                     uav_client_t *client,
                     const uav_waypoint_t *items,
                     uint16_t count
                 );
UAV_API uint32_t uav_client_send_set_mode(uav_client_t *client, uint8_t mode);
UAV_API uint32_t uav_client_send_subscribe(
                     uav_client_t *client,
                     uint32_t uav_id,
                     uint8_t rate_hz
                 );
UAV_API uint32_t uav_client_send_unsubscribe(uav_client_t *client);
UAV_API uint32_t uav_client_send_get_status(uav_client_t *client);
UAV_API uint32_t uav_client_send_get_history(
                     uav_client_t *client,
                     uint64_t from_ms,
                     uint64_t to_ms,
                     uint32_t max_samples
                 );

#endif /* UAV_CLIENT_H */
