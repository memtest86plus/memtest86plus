// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_SKGE_MEMTEST_H
#define NET_SKGE_MEMTEST_H
#include "../memtest_common.h"
#define SKGE_MEMORY_BUDGET 114688u

size_t skge_memtest_memory_size(void);
const struct pci_device_id *skge_memtest_match(uint16_t vendor, uint16_t device);
bool skge_memtest_start(net_interface_t *interface);
void skge_memtest_poll(netdrv_memtest_state_t *s);
void skge_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s);
bool skge_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length);
bool skge_memtest_stop(netdrv_memtest_state_t *s);
bool skge_memtest_pending(netdrv_memtest_state_t *s);

#endif
