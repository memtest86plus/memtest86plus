// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_NETCONSOLE_H
#define NET_NETCONSOLE_H

#include "core.h"

typedef struct {
    uint16_t length;
    char bytes[NET_PAYLOAD_MAX];
} net_record_t;

typedef struct {
    uint32_t head;
    uint32_t tail;
    bool corrupt;
    uint32_t sequence[NET_QUEUE_RECORDS];
    net_record_t records[NET_QUEUE_RECORDS];
} net_queue_t;

void net_queue_record(net_interface_t *interface, const char *record, size_t length);
void net_queue_service(net_interface_t *interface, uint64_t now);
uint32_t net_queue_depth(const net_interface_t *interface);
static inline bool net_queue_pending(net_interface_t *interface)
{
    return net_queue_depth(interface) != 0;
}

static inline bool net_loss_pending(net_interface_t *interface)
{
    return __atomic_load_n(&interface->records_lost, __ATOMIC_RELAXED) > __atomic_load_n(&interface->loss_reported, __ATOMIC_RELAXED);
}

#endif
