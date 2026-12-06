#include "config.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int hex_decode(const char *text, uint8_t *out, size_t n) {
    if (strlen(text) != n * 2)
        return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned x;
        char pair[3] = {text[2 * i], text[2 * i + 1], 0};
        if (strspn(pair, "0123456789abcdefABCDEF") != 2 || sscanf(pair, "%x", &x) != 1)
            return -1;
        out[i] = (uint8_t)x;
    }
    return 0;
}
int accounts_load(const char *path, account_t *accounts, size_t *count) {
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    char line[512], id[32], salt[33], hash[65], extra;
    int role;
    (*count) = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n')
            continue;
        if (sscanf(line, "%31s %d %32s %64s %c", id, &role, salt, hash, &extra) != 4 ||
            (*count) == ACCOUNT_MAX || (role != 1 && role != 2)) {
            fclose(f);
            return -1;
        }
        account_t *a = &accounts[(*count)];
        memset(a, 0, sizeof(*a));
        if (hex_decode(salt, a->salt, 16) || hex_decode(hash, a->hash, 32)) {
            fclose(f);
            return -1;
        }
        for (size_t j = 0; j < (*count); j++)
            if (!strcmp(accounts[j].id, id)) {
                fclose(f);
                return -1;
            }
        strcpy(a->id, id);
        a->role = role;
        (*count)++;
    }
    int bad = ferror(f);
    fclose(f);
    return bad || !(*count) ? -1 : 0;
}
int config_load(const char *path, config_t *c) {
    *c = (config_t){.tcp_port = 8080,
                    .udp_port = 8081,
                    .ping_ms = 2000,
                    .timeout_ms = 6000,
                    .auth_ms = 5000,
                    .command_ms = 5000,
                    .batt_mv = 10500,
                    .radius_m = 500};
    strcpy(c->accounts, "config/accounts.txt");
    strcpy(c->log, "telemetry_log.csv");
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    char line[1024], key[64], value[512], extra;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '#' || *p == '\n' || !*p)
            continue;
        if (sscanf(p, "%63[^=]=%511s %c", key, value, &extra) != 2) {
            fclose(f);
            return -1;
        }
        if (!strcmp(key, "accounts")) {
            strcpy(c->accounts, value);
            continue;
        }
        if (!strcmp(key, "log")) {
            strcpy(c->log, value);
            continue;
        }
        char *end;
        errno = 0;
        long n = strtol(value, &end, 10);
        if (errno || *end || n < 1 || n > 100000000) {
            fclose(f);
            return -1;
        }
        if (!strcmp(key, "tcp_port"))
            c->tcp_port = (int)n;
        else if (!strcmp(key, "udp_port"))
            c->udp_port = (int)n;
        else if (!strcmp(key, "ping_ms"))
            c->ping_ms = (int)n;
        else if (!strcmp(key, "timeout_ms"))
            c->timeout_ms = (int)n;
        else if (!strcmp(key, "auth_ms"))
            c->auth_ms = (int)n;
        else if (!strcmp(key, "command_ms"))
            c->command_ms = (int)n;
        else if (!strcmp(key, "batt_mv"))
            c->batt_mv = (int)n;
        else if (!strcmp(key, "radius_m"))
            c->radius_m = (double)n;
        else {
            fclose(f);
            return -1;
        }
    }
    int bad = ferror(f);
    fclose(f);
    return bad || c->tcp_port > 65535 || c->udp_port > 65535 || c->timeout_ms <= c->ping_ms ||
                   c->batt_mv > 65535
               ? -1
               : 0;
}
