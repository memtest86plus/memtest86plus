// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_INTERNAL_H
#define NET_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAC_ADDR_LEN 6
#define NET_MAX_TARGETS 4
#define NET_MAX_CONTROLLERS 32
#define NET_PAYLOAD_MAX 256
/* Largest generated frame is 298 bytes (14 + 20 + 8 + 256). */
#define NET_FRAME_MAX 512
#define NET_SMALL_FRAME_MAX 64
/* Fatal diagnostic rows shared by the core and PCI quarantine paths; the
 * on-screen network status rows start later (see core.c). */
#define NET_STATUS_INTX_ROW 5
/* 32 data slots plus the reserved boundary slots; the queue was deliberately
 * enlarged from 16 so a burst of diagnostics survives a slow service pass. */
#define NET_QUEUE_RECORDS 36
/* Slots kept for boundary/error records instead of periodic ticks: a link-up
 * and link-down plus a loss and an error record can arrive together. */
#define NET_QUEUE_RESERVED 4

_Static_assert(NET_QUEUE_RESERVED < NET_QUEUE_RECORDS, "queue reserves slots");

/* ARP retry and neighbour lifetimes. */
#define NET_ARP_RETRY_MS 1000
#define NET_ARP_RETRY_LIMIT 3
#define NET_ARP_RETRY_BACKOFF_MS 10000
#define NET_NEIGHBOR_LIFETIME_MS 60000
#define NET_NEIGHBOR_MAX_MS 300000
#define NET_TX_BACKOFF_MS 200
/* Let a freshly reported link settle before draining queued output; the
 * first UDP frame can otherwise be lost at the link-up edge. */
#define NET_LINK_SETTLE_MS 200
/* Minimum spacing between ARP replies: 10/s per interface.  A normal peer
 * needs one reply; a flood is clamped without affecting resolution. */
#define NET_ARP_REPLY_MS 100
/* Bound receive-ring work per interface; TX and link polling stay on the normal service cadence. */
#define NET_RX_POLL_MS 1
/* Loss and console timing. */
#define NET_LOSS_REPORT_MS 1000
#define NET_CONSOLE_REDRAW_MS 10000

/* Queue and console service budgets.  The reserved slots keep room for
 * boundary and error records; periodic ticks are dropped first. */
#define NET_QUEUE_BUDGET 4
#define NET_QUEUE_BUDGET_CATCHUP 16
#define NET_CONSOLE_BUDGET 4
#define NET_CONSOLE_BUDGET_CATCHUP 16
#define NET_FLUSH_MAX_MS 1000
#define NET_SUSPEND_HANDOFF_MS 100
/* Bounded even if the timestamp source does not advance. */
#define NET_SUSPEND_SPINS (NET_SUSPEND_HANDOFF_MS * 1000 / NET_POLL_INTERVAL_US)
/* The link-event critical section is a handful of stores; bound the retry. */
#define NET_LINK_LOCK_SPINS 100000
#define NET_IOMMU_DISABLE_MS 1000
/* Bound the disable poll even if the timestamp source does not advance. */
#define NET_IOMMU_DISABLE_SPINS 100000
#define NET_POLL_INTERVAL_US 100
_Static_assert(1000 % NET_POLL_INTERVAL_US == 0, "poll interval divides a millisecond");

/* Never store pointers into the movable program in permanent state. */
typedef enum {
    NET_DRIVER_NONE,
    NET_DRIVER_INTEL,
    NET_DRIVER_REALTEK,
    NET_DRIVER_SKGE,
    NET_DRIVER_SKY2,
    NET_DRIVER_TG3,
    NET_DRIVER_BNXT,
    NET_DRIVER_INTELX,
    NET_DRIVER_MARVELL
} net_driver_t;

typedef enum { NET_UNUSED, NET_PREPARED, NET_RUNNING, NET_FAILED, NET_QUARANTINED } net_state_t;

typedef enum {
    NET_SKIP_NONE,
    NET_SKIP_BUDGET,
    NET_SKIP_ARENA,
    NET_SKIP_PREPARE,
    NET_SKIP_START,
    NET_SKIP_GUARD,
} net_skip_t;

_Static_assert(NET_SKIP_GUARD == 5, "net_info_t.skip values follow net_skip_t");

/* Sub-reason for NET_SKIP_PREPARE: a rejected target reports skip=3,N on
 * both the ev=net record and the on-screen status row. */
typedef enum {
    NET_PREPARE_NONE,       /* 0 */
    NET_PREPARE_SELECT,     /* 1 selector resolved to no supported controller */
    NET_PREPARE_COMMAND,    /* 2 command register not quiescent */
    NET_PREPARE_CAPS,       /* 3 capability chain, PM or MSI/MSI-X rejected */
    NET_PREPARE_CAP_CLEAR,  /* 4 required capability control bits did not clear */
    NET_PREPARE_BAR,        /* 5 BAR sizing or overlap */
    NET_PREPARE_BRIDGE,     /* 6 enclosing bridge does not forward */
    NET_PREPARE_IMAGE,      /* 7 aperture overlaps the loaded image */
    NET_PREPARE_MEMORY,     /* 8 memory-map exclusion failed */
    NET_PREPARE_IOMMU,      /* 9 IOMMU reservation or disable rollback */
} net_prepare_reason_t;

_Static_assert(NET_PREPARE_CAP_CLEAR == 4, "prepare sub-reasons follow validation order");
_Static_assert(NET_PREPARE_IOMMU == 9, "skip=3,N sub-reasons are documented in doc/networking.md");

/* Sub-reason for NET_SKIP_START. */
typedef enum {
    NET_START_NONE,
    NET_START_DRIVER,   /* driver open/start returned failure */
    NET_START_POOL,     /* compatibility iobuf pool allocation failed */
    NET_START_MAC,      /* driver did not publish a valid unicast MAC */
} net_start_reason_t;

_Static_assert(NET_START_MAC == 3, "net_info_t.start values follow net_start_reason_t");

typedef struct {
    uint8_t bus, device, function;
} net_identity_t;

#endif
