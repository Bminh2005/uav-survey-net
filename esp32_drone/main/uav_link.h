#ifndef UAV_LINK_H
#define UAV_LINK_H
#include <stdbool.h>
#include <stdint.h>

/* Callbacks run in the network task; never perform motor I/O here. */
void uav_link_start(void);
uint16_t uav_command(uint8_t type, const uint8_t *payload, uint32_t length);
void uav_link_alive(bool alive);
void uav_telemetry(uint8_t payload[52]);
/* Deferred calibration: ACK is emitted only after the worker completes. */
#define UAV_COMMAND_PENDING UINT16_MAX
bool uav_calibration_result(uint16_t *status);
#endif
