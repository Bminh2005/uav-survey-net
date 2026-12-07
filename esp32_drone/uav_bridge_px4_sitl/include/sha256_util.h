/* sha256_util.h */
#ifndef SHA256_UTIL_H
#define SHA256_UTIL_H
#include <stdint.h>
#include <stddef.h>
void sha256_buf(const void *data, size_t len, uint8_t out[32]);
void sha256_concat(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[32]);
#endif