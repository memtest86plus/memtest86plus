// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_ETHERNET_H
#define IPXE_ETHERNET_H
#include <stdbool.h>
#include <stdint.h>
#include <ipxe/if_ether.h>

static inline bool is_valid_ether_addr(const uint8_t *addr) {
    uint8_t combined = 0;
    for (unsigned i = 0; i < ETH_ALEN; i++) {
        combined |= addr[i];
    }
    return combined && !(addr[0] & 1);
}

static inline const char *eth_ntoa(const void *addr) {
    static const char hex[] = "0123456789abcdef";
    static char text[18];
    const uint8_t *bytes = addr;
    for (unsigned i = 0; i < ETH_ALEN; i++) {
        text[i * 3] = hex[bytes[i] >> 4];
        text[i * 3 + 1] = hex[bytes[i] & 0xf];
        text[i * 3 + 2] = (i == ETH_ALEN - 1) ? '\0' : ':';
    }
    return text;
}
#endif
