// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_ARP_H
#define NET_ARP_H

#include "core.h"

bool net_arp_resolve(net_interface_t *interface, uint64_t now);
bool net_arp_announce(net_interface_t *interface, uint64_t now);
void net_arp_receive(net_interface_t *interface, const uint8_t *frame, size_t length);

#endif
