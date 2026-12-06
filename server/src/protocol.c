#include "protocol.h"
#include <limits.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
uint16_t get_u16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint32_t get_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
uint64_t get_u64(const uint8_t *p) { return ((uint64_t)get_u32(p) << 32) | get_u32(p + 4); }
void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
void put_u32(uint8_t *p, uint32_t v) {
    for (int i = 3; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}
void put_u64(uint8_t *p, uint64_t v) {
    put_u32(p, (uint32_t)(v >> 32));
    put_u32(p + 4, (uint32_t)v);
}
void frame_pack(uint8_t *p, uint8_t t, uint32_t s, uint32_t n) {
    put_u16(p, 0xbeef);
    p[2] = 1;
    p[3] = t;
    put_u32(p + 4, s);
    put_u32(p + 8, n);
}
int frame_validate(const uint8_t *p) {
    if (get_u16(p) != 0xbeef)
        return ERR_BAD_MAGIC;
    if (p[2] != 1)
        return ERR_BAD_VERSION;
    return get_u32(p + 8) > MAX_PAYLOAD ? ERR_PAYLOAD_TOO_BIG : OK;
}
/* Crypto belongs to the library; this project only defines the wire protocol. */
int random_bytes(uint8_t *p, size_t n) {
    return n <= INT_MAX && RAND_bytes(p, (int)n) == 1 ? 0 : -1;
}
int sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    return EVP_Digest(data, len, out, NULL, EVP_sha256(), NULL) == 1 ? 0 : -1;
}
