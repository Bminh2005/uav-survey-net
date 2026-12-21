/* sha256_util.c */
#include "sha256_util.h"
#include <openssl/evp.h>
#include <stdlib.h>

void sha256_buf(const void *d, size_t n, uint8_t out[32])
{
    if (EVP_Digest(d, n, out, NULL, EVP_sha256(), NULL) != 1)
        abort();
}

void sha256_concat(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[32])
{
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    int ok = ctx && EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) == 1 &&
             EVP_DigestUpdate(ctx, a, alen) == 1 &&
             EVP_DigestUpdate(ctx, b, blen) == 1 &&
             EVP_DigestFinal_ex(ctx, out, NULL) == 1;
    EVP_MD_CTX_free(ctx);
    if (!ok)
        abort();
}
