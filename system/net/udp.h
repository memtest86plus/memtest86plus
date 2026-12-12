// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_UDP_H
#define NET_UDP_H

#include "core.h"
#include "packet.h"
#include "protocol.h"

#define NET_UDP_PAYLOAD_OFFSET (ETH_HEADER_LEN + IPV4_HEADER_LEN + UDP_HEADER_LEN)

typedef struct {
    net_packet_t packet;
    uint64_t now;
    uint16_t id;
} net_udp_frame_t;
_Static_assert(sizeof(net_udp_frame_t) >= NET_DIAG_WORDS * sizeof(uint32_t),
               "scratch frame holds driver diagnostics");

/* Per-interface scratch frame reserved before driver_base in net_init(). */
static inline net_udp_frame_t *net_interface_udp_frame(net_interface_t *interface)
{
    if (!interface || !interface->frame_offset || interface->frame_offset > interface->arena.size ||
        sizeof(net_udp_frame_t) > interface->arena.size - interface->frame_offset ||
        interface->frame_offset > UINTPTR_MAX - interface->arena.cpu) {
        return NULL;
    }
    return (net_udp_frame_t *)(interface->arena.cpu + interface->frame_offset);
}

bool net_udp_frame_begin(net_interface_t *interface, net_udp_frame_t *frame);
bool net_udp_frame_send(net_interface_t *interface, net_udp_frame_t *frame, size_t length);
bool net_udp_send(net_interface_t *interface, const void *payload, size_t length);

#endif
