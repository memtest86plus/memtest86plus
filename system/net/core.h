// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_CORE_H
#define NET_CORE_H

#include "config.h"
#include "net.h"
#include "pci.h"
#include "dma.h"
#include "time.h"
#include "../pci.h"
#include "../memsize.h"

/* Pinned arena alignment and the unit used to round an allocation up. */
#define NET_ARENA_ALIGN ((size_t)PAGE_SIZE)

_Static_assert(NET_INFO_MAX >= NET_MAX_TARGETS, "configured targets fit in net_info()");
_Static_assert(NET_INFO_MAX < NET_MAX_CONTROLLERS, "net_info() intentionally reports a bounded prefix");

#define NET_DIRTY_ROWS 25
#define NET_DIRTY_BLOCKS 5
#define NET_DIRTY_BLOCK_SIZE 16

typedef struct net_interface {
    net_target_t target;
    net_pci_resources_t resources;
    net_arena_t arena;
    /* Service-owned deadlines, ordered by alignment before the smaller fields. */
    uint64_t tx_deadline;
    uint64_t neighbor_expires, neighbor_max, arp_deadline;
    uint64_t loss_deadline;
    uint64_t redraw_deadline;
    uint64_t gratuitous_arp_deadline;
    uint64_t link_settle_deadline;
#if CONFIG_NET_RX
    uint64_t arp_reply_deadline;
    uint64_t rx_poll_deadline;
#endif
    uintptr_t mmio;
    /* Arena and guard bookkeeping, owned by the service path. */
    uint32_t driver_offset, driver_base; /* Driver-private state and its start. */
    uint32_t guard_offset, guard_size;
    uint32_t queue_offset;
    uint32_t frame_offset;
    uint32_t loss_reported;
    /* Report-only counters and loss timestamp, read and written with relaxed
     * atomics or net_counter_increment(). */
    uint32_t records_lost;
    uint32_t loss_ts_ds;
    /* Link-event timestamps and sequence numbers. */
    uint32_t link_up_time_ms, link_down_time_ms;
    uint32_t link_up_seq, link_down_seq, link_event_seq;
    /* Report-only counters, updated with net_counter_increment(). */
    uint32_t duplicate_ip;
    uint32_t arp_misses, tx_errors;
    uint32_t rx_drops, rx_other, link_drops;
#if CONFIG_NET_RX
    uint32_t arp_reply_drops;
#endif
#if CONFIG_NET_DIAGS
    uint32_t diag[NET_DIAG_WORDS];
#endif
    uint16_t ip_id;
    /* Single-byte report-only state; readers cannot see a torn value. */
    uint8_t index, state, mac[MAC_ADDR_LEN];
    uint8_t neighbor[MAC_ADDR_LEN], arp_retries;
    uint8_t dirty[NET_DIRTY_ROWS];
    uint8_t dirty_row;
    bool neighbor_valid;
    bool link_up;
    bool started;
    bool tx_busy;
    bool drain_incomplete;
    bool loss_ts_valid;
    /* Serializes loss-count/timestamp publication against report clearing. */
    volatile bool loss_lock;
    bool gratuitous_arp_pending;
    bool link_up_pending;
    bool link_down_pending;
    bool link_up_time_set;
    bool link_down_time_set;
    volatile bool link_event_lock;
} net_interface_t;

_Static_assert(sizeof(net_interface_t) <= 832, "interface state stays compact");

/* A static next-hop MAC removes both ARP and the receive path. */
static inline bool net_interface_rx_enabled(const net_interface_t *interface)
{
    return CONFIG_NET_RX && !interface->target.neighbor_static;
}

/* Rate-limit receive polling so a flood cannot consume the test loop. */
#if CONFIG_NET_RX
static inline bool net_interface_rx_poll_due(net_interface_t *interface, uint64_t now)
{
    if (!net_expired(now, interface->rx_poll_deadline)) {
        return false;
    }
    interface->rx_poll_deadline = net_deadline(now, NET_RX_POLL_MS);
    return true;
}
#else
static inline bool net_interface_rx_poll_due(net_interface_t *interface, uint64_t now)
{
    (void)interface;
    (void)now;
    return false;
}
#endif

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

static inline void net_link_up_reset(net_interface_t *interface)
{
    interface->arp_retries = 0;
    interface->arp_deadline = 0;
    interface->loss_deadline = 0;
#if CONFIG_NET_RX
    interface->arp_reply_deadline = 0;
    interface->rx_poll_deadline = 0;
#endif
    net_tx_deadline_store(interface, 0);
}

/* A newly up link may still be settling; avoid losing the first UDP frame. */
static inline bool net_link_settling(const net_interface_t *interface, uint64_t now)
{
    return interface->link_settle_deadline && !net_expired(now, interface->link_settle_deadline);
}

/* Shared service pacing gate for queued, console and UDP frame output.
 * Callers keep explicit state checks and link-drop accounting separately. */
#ifdef NET_HOSTED
static inline bool net_interface_tx_gated(const net_interface_t *interface, uint64_t now)
{
    if (!interface->link_up || net_link_settling(interface, now)) {
        return true;
    }
    return net_send_blocked(interface, now);
}
#else
bool net_interface_tx_gated(const net_interface_t *interface, uint64_t now);
#endif

/* Diagnostics-only counters: relaxed ordering is sufficient, and saturation
 * at UINT32_MAX is the only property callers rely on. */
static inline void net_counter_increment(uint32_t *counter)
{
    uint32_t value = __atomic_load_n(counter, __ATOMIC_RELAXED);
    while (value != UINT32_MAX && !__atomic_compare_exchange_n(counter, &value, value + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        // Do nothing.
    }
}

static inline void net_diag_clear(net_interface_t *interface)
{
#if CONFIG_NET_DIAGS
    __builtin_memset(interface->diag, 0, sizeof interface->diag);
#else
    (void)interface;
#endif
}

static inline void net_diag_copy(net_info_t *info, const net_interface_t *interface)
{
#if CONFIG_NET_DIAGS
    if (interface) {
        __builtin_memcpy(info->diag, interface->diag, sizeof info->diag);
    } else {
        __builtin_memset(info->diag, 0, sizeof info->diag);
    }
#else
    (void)info;
    (void)interface;
#endif
}

static inline uint32_t *net_diag_words(net_interface_t *interface)
{
#if CONFIG_NET_DIAGS
    return interface->diag;
#else
    /* The discarded scratch frame is reserved before driver start. */
    return (uint32_t *)(interface->arena.cpu + interface->frame_offset);
#endif
}

static inline void net_driver_quarantine(net_interface_t *interface)
{
    const net_identity_t *id = &interface->resources.controller.id;
    pci_config_write16(id->bus, id->device, id->function, 4, 0);
    interface->state = NET_QUARANTINED;
}

size_t net_driver_memory(net_driver_t driver);
size_t net_driver_budget(net_driver_t driver);

/* Transmit copies the entire frame before returning success. */
bool net_driver_transmit(net_interface_t *interface, const void *frame, size_t length);
bool net_driver_poll(net_interface_t *interface);
void net_driver_diag(net_interface_t *interface);
bool net_driver_start(net_interface_t *interface);
bool net_driver_stop(net_interface_t *interface);
bool net_driver_pending(net_interface_t *interface);

void net_link_event_changed(net_interface_t *interface, bool up);
void net_link_event_poll(net_interface_t *interface, uint64_t now);

#endif
