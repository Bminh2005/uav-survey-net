#include "protocol.h"
#include <errno.h>
#include <string.h>
#include <sys/random.h>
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
int random_bytes(uint8_t *p, size_t n) {
    while (n) {
        ssize_t r = getrandom(p, n, 0);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (!r)
            return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}
static uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
/* SHA-256, FIPS 180-4. Input is bounded authentication material. */
void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t blocks = (len + 9 + 63) / 64;
    for (size_t b = 0; b < blocks; b++) {
        uint8_t chunk[64] = {0};
        uint32_t w[64];
        for (size_t j = 0; j < 64; j++) {
            size_t pos = b * 64 + j;
            if (pos < len)
                chunk[j] = data[pos];
            else if (pos == len)
                chunk[j] = 0x80;
        }
        if (b == blocks - 1)
            put_u64(chunk + 56, (uint64_t)len * 8);
        for (int i = 0; i < 16; i++)
            w[i] = get_u32(chunk + i * 4);
        for (int i = 16; i < 64; i++) {
            uint32_t a = w[i - 15], z = w[i - 2];
            w[i] = w[i - 16] + (rotr(a, 7) ^ rotr(a, 18) ^ (a >> 3)) + w[i - 7] +
                   (rotr(z, 17) ^ rotr(z, 19) ^ (z >> 10));
        }
        uint32_t a = h[0], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], z = h[7], bb = h[1];
        for (int i = 0; i < 64; i++) {
            uint32_t t =
                z + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            uint32_t u = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
            z = g;
            g = f;
            f = e;
            e = d + t;
            d = c;
            c = bb;
            bb = a;
            a = t + u;
        }
        h[0] += a;
        h[1] += bb;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += z;
    }
    for (int i = 0; i < 8; i++)
        put_u32(out + i * 4, h[i]);
}
