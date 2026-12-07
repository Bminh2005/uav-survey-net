/* sha256_util.c */
#include "sha256_util.h"
#include <openssl/sha.h>

void sha256_buf(const void *d, size_t n, uint8_t out[32]) { SHA256(d, n, out); }

void sha256_concat(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[32])
{
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, a, alen);
    SHA256_Update(&ctx, b, blen);
    SHA256_Final(out, &ctx);
}