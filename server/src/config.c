#include "config.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int hex_decode(const char *text, uint8_t *out, size_t n) {
    if (strlen(text) != n * 2 || strspn(text, "0123456789abcdefABCDEF") != n * 2)
        return -1;
    for (size_t i = 0; i < n; i++)
        if (sscanf(text + 2 * i, "%2hhx", &out[i]) != 1)
            return -1;
    return 0;
}
int accounts_load(const char *path, account_t *accounts, size_t *count) {
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    char line[512], id[32], salt[33], hash[65], extra;
    int role, result = -1;
    (*count) = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n')
            continue;
        if (sscanf(line, "%31s %d %32s %64s %c", id, &role, salt, hash, &extra) != 4 ||
            (*count) == ACCOUNT_MAX || (role != 1 && role != 2))
            goto done;
        account_t *a = &accounts[(*count)];
        memset(a, 0, sizeof(*a));
        if (hex_decode(salt, a->salt, 16) || hex_decode(hash, a->hash, 32))
            goto done;
        for (size_t j = 0; j < (*count); j++)
            if (!strcmp(accounts[j].id, id))
                goto done;
        strcpy(a->id, id);
        a->role = role;
        (*count)++;
    }
    result = ferror(f) || !(*count) ? -1 : 0;
done:
    fclose(f);
    return result;
}
int config_load(const char *path, config_t *c) {
    *c = (config_t){.tcp_port = 8080,
                    .udp_port = 8081,
                    .ping_ms = 2000,
                    .timeout_ms = 6000,
                    .auth_ms = 5000,
                    .command_ms = 5000,
                    .user_loss_ms = 5000,
                    .pong_loss_ms = 4500};
    strcpy(c->accounts, "config/accounts.txt");
    strcpy(c->log, "telemetry_log.csv");
    strcpy(c->real_uav, "uav01");
    strcpy(c->sim_uav, "uav01-sim");
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    const char *names[] = {"tcp_port", "udp_port", "ping_ms", "timeout_ms", "auth_ms", "command_ms",
                           "user_loss_ms", "pong_loss_ms"};
    int *fields[] = {&c->tcp_port, &c->udp_port, &c->ping_ms, &c->timeout_ms, &c->auth_ms,
                     &c->command_ms, &c->user_loss_ms, &c->pong_loss_ms};
    int result = -1;
    char line[1024], key[64], value[512], extra;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '#' || *p == '\n' || !*p)
            continue;
        if (sscanf(p, "%63[^=]=%511s %c", key, value, &extra) != 2)
            goto done;
        if (!strcmp(key, "accounts")) {
            strcpy(c->accounts, value);
            continue;
        }
        if (!strcmp(key, "log")) {
            strcpy(c->log, value);
            continue;
        }
        if (!strcmp(key, "real_uav") || !strcmp(key, "sim_uav")) {
            if (strlen(value) > 31) goto done;
            strcpy(!strcmp(key, "real_uav") ? c->real_uav : c->sim_uav, value);
            continue;
        }
        char *end;
        errno = 0;
        long n = strtol(value, &end, 10);
        if (errno || *end || n < 1 || n > 100000000)
            goto done;
        size_t i = 0;
        while (i < sizeof(names) / sizeof(names[0]) && strcmp(key, names[i]))
            i++;
        if (i == sizeof(names) / sizeof(names[0]))
            goto done;
        *fields[i] = (int)n;
    }
    result = ferror(f) || c->tcp_port > 65535 || c->udp_port > 65535 ||
             c->timeout_ms <= c->ping_ms || !strcmp(c->real_uav, c->sim_uav) ? -1 : 0;
done:
    fclose(f);
    return result;
}
