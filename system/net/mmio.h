// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_MMIO_H
#define NET_MMIO_H

#include "pci.h"

/* Reason for the first MMIO mapping failure since the last clear. */
typedef enum {
    NET_MMIO_OK = 0,
    NET_MMIO_RANGE = 1,     /* invalid BAR base/size/offset/overflow */
    NET_MMIO_PAT = 2,       /* no usable uncached PAT entry */
    NET_MMIO_ARENA = 3,     /* page-table/metadata arena allocation failed */
    NET_MMIO_OVERLAP = 4,   /* BAR already owned by another controller */
    NET_MMIO_APERTURE = 5,  /* aperture table is full */
    NET_MMIO_SPLIT = 6,     /* page-table split table is full */
    NET_MMIO_MAP = 7,       /* map_region() failed */
} net_mmio_reason_t;

_Static_assert(NET_MMIO_MAP == 7, "doc/networking.md mmio codes follow the enum");

void net_mmio_reason_clear(void);
net_mmio_reason_t net_mmio_reason(void);

uintptr_t net_mmio_map(const net_bar_t *bar, uint32_t offset, uint32_t size);
uint64_t net_mmio_pde(uint64_t physical, uint64_t fallback);
uint64_t net_mmio_base(uint64_t entry);
void net_reconnect(void);

#ifdef NET_HOSTED
void net_mmio_reset(void);
#endif

#endif
