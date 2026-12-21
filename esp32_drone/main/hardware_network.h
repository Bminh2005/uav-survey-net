#ifndef HARDWARE_NETWORK_H
#define HARDWARE_NETWORK_H
#include "state_estimator.h"

/* The stabilizer remains the sole owner of flight_control_step/motor I/O. */
void hardware_network_start(drone_setpoint_t *setpoint);
drone_setpoint_t hardware_network_snapshot(const uav_state_t *state);
#endif
