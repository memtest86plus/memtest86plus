// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_INTERNAL_H
#define NET_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAC_ADDR_LEN 6
#define NET_MAX_TARGETS 4
#define NET_MAX_CONTROLLERS 32
#define NET_PAYLOAD_MAX 512
#define NET_FRAME_MAX 1518
#define NET_SMALL_FRAME_MAX 64
#define NET_QUEUE_RECORDS 16

/* ARP retry and neighbour lifetimes. */
#define NET_ARP_RETRY_MS 1000
#define NET_ARP_RETRY_LIMIT 3
#define NET_ARP_RETRY_BACKOFF_MS 10000
#define NET_NEIGHBOR_LIFETIME_MS 60000
#define NET_NEIGHBOR_MAX_MS 300000
#define NET_TX_BACKOFF_MS 200
/* Minimum spacing between ARP replies: 10/s per interface.  A normal peer
 * needs one reply; a flood is clamped without affecting resolution. */
#define NET_ARP_REPLY_MS 100
/* Loss and console timing. */
#define NET_LOSS_REPORT_MS 1000
#define NET_CONSOLE_REDRAW_MS 10000

/* Queue and console service budgets. */
#define NET_QUEUE_BUDGET 4
#define NET_QUEUE_BUDGET_CATCHUP 16
#define NET_CONSOLE_BUDGET 4
#define NET_CONSOLE_BUDGET_CATCHUP 16
#define NET_FLUSH_MAX_MS 1000
#define NET_SUSPEND_HANDOFF_MS 100
#define NET_IOMMU_DISABLE_MS 1000
#define NET_POLL_INTERVAL_US 100
_Static_assert(1000 % NET_POLL_INTERVAL_US == 0, "poll interval divides a millisecond");

/* Never store pointers into the movable program in permanent state. */
typedef enum { NET_DRIVER_NONE, NET_DRIVER_INTEL, NET_DRIVER_REALTEK } net_driver_t;

typedef enum { NET_UNUSED, NET_PREPARED, NET_RUNNING, NET_FAILED, NET_QUARANTINED } net_state_t;

typedef struct {
    uint8_t bus, device, function;
} net_identity_t;

#endif
