// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_REALTEK_MEMTEST_H
#define NET_REALTEK_MEMTEST_H
#include "../memtest_common.h"
#define REALTEK_MEMORY_BUDGET 118784u

size_t realtek_memtest_memory_size(void);
const struct pci_device_id *realtek_memtest_match(uint16_t vendor, uint16_t device);
void realtek_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s);
bool realtek_memtest_start(net_interface_t *interface);
void realtek_memtest_poll(netdrv_memtest_state_t *s);
bool realtek_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length);
bool realtek_memtest_stop(netdrv_memtest_state_t *s);
bool realtek_memtest_pending(netdrv_memtest_state_t *s);

#endif
