// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_INTELX_MEMTEST_H
#define NET_INTELX_MEMTEST_H
#include "../memtest_common.h"
#define INTELX_MEMORY_BUDGET 122880u

size_t intelx_memtest_memory_size(void);
const struct pci_device_id *intelx_memtest_match(uint16_t vendor, uint16_t device);
bool intelx_memtest_start(net_interface_t *interface);
void intelx_memtest_poll(netdrv_memtest_state_t *s);
void intelx_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s);
bool intelx_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length);
bool intelx_memtest_stop(netdrv_memtest_state_t *s);
bool intelx_memtest_pending(netdrv_memtest_state_t *s);

#endif
