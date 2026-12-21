#ifndef CONFIG_H
#define CONFIG_H
#include <stddef.h>
#include <stdint.h>
#define ACCOUNT_MAX 128
typedef struct {
    char id[32];
    int role;
    uint8_t salt[16], hash[32];
} account_t;
typedef struct {
    int tcp_port, udp_port, ping_ms, timeout_ms, auth_ms, command_ms;
    int user_loss_ms, pong_loss_ms;
    char accounts[512], log[512];
    char real_uav[32], sim_uav[32];
} config_t;
int config_load(const char *path, config_t *c);
int accounts_load(const char *path, account_t *accounts, size_t *count);
#endif
