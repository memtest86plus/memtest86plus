// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_MARVELL_MEMTEST_H
#define NET_MARVELL_MEMTEST_H
#include "../memtest_common.h"
#define MARVELL_MEMORY_BUDGET 114688u

size_t marvell_memtest_memory_size(void);
const struct pci_device_id *marvell_memtest_match(uint16_t vendor, uint16_t device);
void marvell_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s);
bool marvell_memtest_start(net_interface_t *interface);
void marvell_memtest_poll(netdrv_memtest_state_t *s);
bool marvell_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length);
bool marvell_memtest_stop(netdrv_memtest_state_t *s);
bool marvell_memtest_pending(netdrv_memtest_state_t *s);

#endif
