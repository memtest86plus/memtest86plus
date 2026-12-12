// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_CORE_H
#define NET_CORE_H

#include "config.h"
#include "pci.h"
#include "dma.h"
#include "time.h"

typedef struct net_interface {
    net_target_t target;
    net_pci_resources_t resources;
    net_arena_t arena;
    /* Service-owned deadlines, ordered by alignment before the smaller fields. */
    uint64_t tx_deadline;
    uint64_t neighbor_expires, neighbor_max, arp_deadline;
#if CONFIG_NET_RX
    uint64_t arp_reply_deadline;
#endif
    uintptr_t mmio;
    uint32_t driver_offset; /* Driver-private state offset within the arena. */
    /* Report-only counters, updated with net_counter_increment(). */
    uint32_t duplicate_ip;
    uint32_t arp_misses, tx_errors;
    uint32_t rx_drops, rx_other, link_drops;
#if CONFIG_NET_RX
    uint32_t arp_reply_drops;
#endif
    uint16_t ip_id;
    /* Single-byte report-only state; readers cannot see a torn value. */
    uint8_t state, mac[MAC_ADDR_LEN];
    uint8_t neighbor[MAC_ADDR_LEN], arp_retries;
    bool neighbor_valid;
    bool link_up;
} net_interface_t;

_Static_assert(sizeof(net_interface_t) <= 640, "interface state stays compact");

/* A static next-hop MAC removes both ARP and the receive path. */
static inline bool net_interface_rx_enabled(const net_interface_t *interface)
{
    return CONFIG_NET_RX && !interface->target.neighbor_static;
}

/* Diagnostics-only reads: relaxed ordering suffices, and the value is never used to synchronize other state. */
static inline uint64_t net_tx_deadline_load(const net_interface_t *interface)
{
    return __atomic_load_n(&interface->tx_deadline, __ATOMIC_RELAXED);
}

static inline void net_tx_deadline_store(net_interface_t *interface, uint64_t value)
{
    __atomic_store_n(&interface->tx_deadline, value, __ATOMIC_RELAXED);
}

static inline uint64_t net_send_blocked_until(const net_interface_t *interface)
{
    uint64_t deadline = net_tx_deadline_load(interface);
    if (!interface->neighbor_valid && interface->arp_deadline > deadline) {
        deadline = interface->arp_deadline;
    }
    return deadline;
}

static inline bool net_send_blocked(const net_interface_t *interface, uint64_t now)
{
    return !net_expired(now, net_send_blocked_until(interface));
}

/* Diagnostics-only counters: relaxed ordering is sufficient, and saturation
 * at UINT32_MAX is the only property callers rely on. */
static inline void net_counter_increment(uint32_t *counter)
{
    uint32_t value = __atomic_load_n(counter, __ATOMIC_RELAXED);
    while (value != UINT32_MAX && !__atomic_compare_exchange_n(counter, &value, value + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        // Do nothing.
    }
}

/* Transmit copies the entire frame before returning success. */
bool net_driver_transmit(net_interface_t *interface, const void *frame, size_t length);
void net_driver_poll(net_interface_t *interface);
bool net_driver_start(net_interface_t *interface);
bool net_driver_stop(net_interface_t *interface);

#endif
