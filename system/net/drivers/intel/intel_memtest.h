// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_INTEL_MEMTEST_H
#define NET_INTEL_MEMTEST_H
#include "../memtest_common.h"
#define INTEL_MEMORY_BUDGET 122880u

size_t intel_memtest_memory_size(void);
const struct pci_device_id *intel_memtest_match(uint16_t vendor, uint16_t device);
bool intel_memtest_start(net_interface_t *interface);
void intel_memtest_poll(netdrv_memtest_state_t *s);
void intel_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s);
bool intel_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length);
bool intel_memtest_stop(netdrv_memtest_state_t *s);
bool intel_memtest_pending(netdrv_memtest_state_t *s);

#endif
