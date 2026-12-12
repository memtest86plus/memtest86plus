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

bool net_udp_frame_begin(net_interface_t *interface, net_udp_frame_t *frame);
bool net_udp_frame_send(net_interface_t *interface, net_udp_frame_t *frame, size_t length);
bool net_udp_send(net_interface_t *interface, const void *payload, size_t length);

#endif
