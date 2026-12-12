// SPDX-License-Identifier: GPL-2.0-only

#include "memtest_common.h"
#include "../ipxe/ipxe_compat.h"

netdrv_memtest_state_t *net_memtest_start_prepare(
    net_interface_t *interface,
    const struct pci_device_id *(*match)(uint16_t vendor, uint16_t device),
    int (*probe)(struct pci_device *pci),
    uint64_t bar_size)
{
    const struct pci_device_id *pci_id = match(interface->resources.controller.vendor, interface->resources.controller.device);
    if (pci_id == NULL) {
        return NULL;
    }
    netdrv_memtest_state_t *s = net_arena_take(&interface->arena, sizeof(*s), 16, &interface->driver_offset);
    if (s) {
        memset(s, 0, sizeof(*s));
        net_memtest_pci_init(&s->pci, interface, pci_id);
        const net_bar_t *bar = net_memtest_mmio_bar(interface, bar_size);
        if (bar) {
            s->pci.membase = bar->base;
        }
        ipxe_compat_set_context(interface);
        if (probe(&s->pci)) {
            return NULL;
        }
    }
    return s;
}
