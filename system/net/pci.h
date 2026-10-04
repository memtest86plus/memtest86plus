// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_PCI_H
#define NET_PCI_H

#include "net_internal.h"

/* Configuration-space offsets used by the network core.  Register numbers
 * are named here rather than in system/pci.h so the networking code does not
 * grow that shared header for its own handful of accesses. */
#define PCI_REVISION_REG 0x08
#define PCI_CLASS_REG    0x0a
#define PCI_HEADER_REG   0x0e

typedef struct {
    net_identity_t id;
    uint16_t vendor, device;
    uint8_t revision, driver;
} net_controller_t;

_Static_assert(NET_MAX_CONTROLLERS <= 32, "controller selection fits in uint32_t");

size_t net_pci_discover(net_controller_t *controllers, size_t capacity);
size_t net_pci_select_device(const net_controller_t *controllers, size_t count,
                             unsigned device_index, unsigned function_index,
                             uint32_t used);
net_driver_t net_driver_match(uint16_t vendor, uint16_t device);

#endif
