// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_IPV4_H
#define NET_IPV4_H

#include "packet.h"

/* True for an address usable as a unicast ARP/IPv4 peer. */
static inline bool net_ipv4_unicast(uint32_t ip)
{
    return ip && ip != UINT32_MAX && (ip >> 28) < 14 && (ip >> 24) != 127;
}

uint32_t net_checksum_add(uint32_t sum, const uint8_t *bytes, size_t length);
uint16_t net_checksum_finish(uint32_t sum);
void net_ipv4_header(uint8_t *header, uint16_t payload_length, uint16_t id, uint32_t source, uint32_t destination);

#endif
