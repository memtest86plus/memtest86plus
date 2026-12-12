// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_UDP_H
#define NET_UDP_H

#include "core.h"

bool net_udp_send(net_interface_t *interface, const void *payload, size_t length);

#endif
