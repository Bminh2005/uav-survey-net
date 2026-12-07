#ifndef PROTOCOL_H
#define PROTOCOL_H
#include <stdint.h>
#include <stddef.h>
#include "config.h"

typedef struct
{
    uint8_t msg_type;
    uint32_t seq;
    uint32_t payload_len;
} frame_hdr_t;

void frame_pack(uint8_t *buf, uint8_t msg_type, uint32_t seq, uint32_t payload_len);
int frame_unpack(const uint8_t *buf, size_t n, frame_hdr_t *h);

/* Big-endian serialization helpers */
void put_u16(uint8_t *b, size_t off, uint16_t v);
void put_u32(uint8_t *b, size_t off, uint32_t v);
void put_u64(uint8_t *b, size_t off, uint64_t v);
void put_i32(uint8_t *b, size_t off, int32_t v);
uint16_t get_u16(const uint8_t *b, size_t off);
uint32_t get_u32(const uint8_t *b, size_t off);
uint64_t get_u64(const uint8_t *b, size_t off);
int32_t get_i32(const uint8_t *b, size_t off);

#endif