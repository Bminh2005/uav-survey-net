#include "protocol.h"
#include <arpa/inet.h>
#include <string.h>

void put_u16(uint8_t *b, size_t off, uint16_t v)
{
    v = htons(v);
    memcpy(b + off, &v, 2);
}
void put_u32(uint8_t *b, size_t off, uint32_t v)
{
    v = htonl(v);
    memcpy(b + off, &v, 4);
}
void put_u64(uint8_t *b, size_t off, uint64_t v)
{
    uint32_t hi = htonl((uint32_t)(v >> 32));
    uint32_t lo = htonl((uint32_t)v);
    memcpy(b + off, &hi, 4);
    memcpy(b + off + 4, &lo, 4);
}
void put_i32(uint8_t *b, size_t off, int32_t v) { put_u32(b, off, (uint32_t)v); }

uint16_t get_u16(const uint8_t *b, size_t off)
{
    uint16_t v;
    memcpy(&v, b + off, 2);
    return ntohs(v);
}
uint32_t get_u32(const uint8_t *b, size_t off)
{
    uint32_t v;
    memcpy(&v, b + off, 4);
    return ntohl(v);
}
uint64_t get_u64(const uint8_t *b, size_t off)
{
    return ((uint64_t)get_u32(b, off) << 32) | get_u32(b, off + 4);
}
int32_t get_i32(const uint8_t *b, size_t off) { return (int32_t)get_u32(b, off); }

void frame_pack(uint8_t *b, uint8_t mt, uint32_t seq, uint32_t plen)
{
    put_u16(b, 0, PROTO_MAGIC);
    b[2] = PROTO_VERSION;
    b[3] = mt;
    put_u32(b, 4, seq);
    put_u32(b, 8, plen);
}

int frame_unpack(const uint8_t *b, size_t n, frame_hdr_t *h)
{
    if (n < FRAME_HDR_LEN)
        return -1;
    if (get_u16(b, 0) != PROTO_MAGIC)
        return -2;
    if (b[2] != PROTO_VERSION)
        return -3;
    h->msg_type = b[3];
    h->seq = get_u32(b, 4);
    h->payload_len = get_u32(b, 8);
    if (h->payload_len > MAX_PAYLOAD)
        return -4;
    return 0;
}