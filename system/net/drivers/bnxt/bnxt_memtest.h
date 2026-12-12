// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_BNXT_MEMTEST_H
#define NET_BNXT_MEMTEST_H
#include "../memtest_common.h"
#define BNXT_MEMORY_BUDGET 131072u

size_t bnxt_memtest_memory_size(void);
const struct pci_device_id *bnxt_memtest_match(uint16_t vendor, uint16_t device);
bool bnxt_memtest_start(net_interface_t *interface);
void bnxt_memtest_poll(netdrv_memtest_state_t *s);
void bnxt_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s);
bool bnxt_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length);
bool bnxt_memtest_stop(netdrv_memtest_state_t *s);
bool bnxt_memtest_pending(netdrv_memtest_state_t *s);

#endif
