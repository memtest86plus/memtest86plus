// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_PACKET_H
#define NET_PACKET_H

#include "net_internal.h"

typedef struct {
    uint16_t length;
    uint8_t bytes[NET_SMALL_FRAME_MAX]; // Enough for ARP packets (when used at all).
} net_small_packet_t;

typedef struct {
    uint16_t length;
    uint8_t bytes[NET_FRAME_MAX];
} net_packet_t;

static inline uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static inline uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t read_le64(const uint8_t *p)
{
    return (uint64_t)read_le32(p) | (uint64_t)read_le32(p + 4) << 32;
}

static inline uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)p[0] << 8 | p[1];
}

static inline uint32_t read_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline void write_le16(uint8_t *p, uint16_t n)
{
    p[0] = n;
    p[1] = n >> 8;
}

static inline void write_le32(uint8_t *p, uint32_t n)
{
    p[0] = n;
    p[1] = n >> 8;
    p[2] = n >> 16;
    p[3] = n >> 24;
}

static inline void write_be16(uint8_t *p, uint16_t n)
{
    p[0] = n >> 8;
    p[1] = n;
}

static inline void write_be32(uint8_t *p, uint32_t n)
{
    p[0] = n >> 24;
    p[1] = n >> 16;
    p[2] = n >> 8;
    p[3] = n;
}

#endif
