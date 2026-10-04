// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_MAC_H
#define NET_MAC_H

#include "net_internal.h"

static inline bool net_mac_is_unicast(const uint8_t mac[MAC_ADDR_LEN]) { unsigned any = 0; for (unsigned i = 0; i < MAC_ADDR_LEN; i++) any |= mac[i]; return any && !(mac[0] & 1); }

#endif
