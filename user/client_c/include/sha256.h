#ifndef UAV_SHA256_H
#define UAV_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    size_t   datalen;
} uav_sha256_ctx_t;

void uav_sha256_init(uav_sha256_ctx_t *ctx);
void uav_sha256_update(uav_sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void uav_sha256_final(uav_sha256_ctx_t *ctx, uint8_t hash[32]);
void uav_sha256_once(const uint8_t *data, size_t len, uint8_t hash[32]);

#endif /* UAV_SHA256_H */
