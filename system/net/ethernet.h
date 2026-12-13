// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_ETHERNET_H
#define NET_ETHERNET_H

#include "core.h"
#include "packet.h"

extern const uint8_t net_broadcast[MAC_ADDR_LEN];

void net_ethernet_header(net_interface_t *interface, uint8_t *frame, const uint8_t mac[MAC_ADDR_LEN], uint16_t type);
bool net_ethernet_send(net_interface_t *interface, uint8_t *frame, size_t length);
#if CONFIG_NET_RX
void net_ethernet_receive(net_interface_t *interface, const uint8_t *frame, size_t length);
#endif
bool net_mac_is_unicast(const uint8_t mac[MAC_ADDR_LEN]);

#endif
