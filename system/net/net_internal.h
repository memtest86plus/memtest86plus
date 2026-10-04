// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_INTERNAL_H
#define NET_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NET_MAX_TARGETS 4
#define NET_MAX_CONTROLLERS 32
#define MAC_ADDR_LEN 6
#define NET_PAYLOAD_MAX 512
#define NET_FRAME_MAX 1518
#define NET_QUEUE_RECORDS 16

/* Never store pointers into the movable program in permanent state. */
typedef enum { NET_DRIVER_NONE, NET_DRIVER_INTEL, NET_DRIVER_REALTEK } net_driver_t;

typedef enum { NET_UNUSED, NET_PREPARED, NET_RUNNING, NET_FAILED, NET_QUARANTINED } net_state_t;

typedef struct {
    uint8_t bus, device, function;
} net_identity_t;

#endif
