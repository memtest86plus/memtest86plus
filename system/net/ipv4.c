// SPDX-License-Identifier: GPL-2.0-only

#include "ipv4.h"
#include "protocol.h"
#include "../../lib/string.h"

uint32_t net_checksum_add(uint32_t sum, const uint8_t *p, size_t length)
{
    while (length >= 2) {
        sum += read_be16(p);
        p += 2;
        length -= 2;
    }
    if (length) {
        sum += (uint16_t)*p << 8;
    }
    return sum;
}

uint16_t net_checksum_finish(uint32_t sum)
{
    while (sum >> 16) {
        sum = (sum & 65535) + (sum >> 16);
    }
    return ~sum;
}

/* 20-byte IPv4 header (RFC 791), carried over Ethernet per RFC 894.
 * Version/IHL is 4/5, TOS is zero, DF is set, TTL is 64 and the protocol is
 * UDP (17). The header checksum is computed with its field zeroed. */
void net_ipv4_header(uint8_t *p, uint16_t length, uint16_t id, uint32_t source, uint32_t dest)
{
    uint16_t ip_len = (uint16_t)(IPV4_HEADER_LEN + length);
    p[0] = IPV4_VERSION_IHL;
    p[IPV4_TOS] = 0;
    write_be16(p + IPV4_TOTAL_LEN, ip_len);
    write_be16(p + IPV4_ID, id);
    write_be16(p + IPV4_FLAGS, IPV4_FLAG_DF);
    p[IPV4_TTL] = IPV4_DEFAULT_TTL;
    p[IPV4_PROTO] = IPV4_PROTO_UDP; /* This helper is UDP-only for now. */
    write_be16(p + IPV4_CHECKSUM, 0);
    write_be32(p + IPV4_SRC, source);
    write_be32(p + IPV4_DST, dest);
    write_be16(p + IPV4_CHECKSUM, net_checksum_finish(net_checksum_add(0, p, IPV4_HEADER_LEN)));
}
