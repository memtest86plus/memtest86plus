// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_PCIDEV_H
#define PPC64_PCIDEV_H
/**
 * \file
 *
 * Provides the list of PCI devices on OpenPOWER machines, and access to
 * their memory. This supplements the architecture independent interface in
 * pci.h, which has no notion of there being several host bridges, each with
 * its own bus numbers and its own mapping from PCI memory addresses to CPU
 * addresses.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * A PCI function listed in the device tree.
 */
typedef struct {
    uint8_t     host_bridge;    // index of the host bridge it is behind
    uint8_t     bus;            // its bus number, as seen by that host bridge
    uint8_t     devfn;          // device number << 3 | function number
    uint8_t     virtual_bus;    // the bus number to use with the pci.h functions
    int16_t     parent;         // index of the bridge it is behind, or -1
    uint16_t    vendor_id;
    uint16_t    device_id;
    uint32_t    class_code;     // base class << 16 | sub-class << 8 | interface
    uint8_t     revision;
} pci_device_t;

/**
 * Collects the PCI host bridges and devices from the device tree. Called
 * once, on the boot CPU, by the platform set-up code.
 */
void pci_scan_device_tree(const void *fdt);

/**
 * Returns the number of PCI devices found.
 */
int pci_num_devices(void);

/**
 * Returns the PCI device with the given index.
 */
const pci_device_t *pci_device(int index);

/**
 * Makes the memory region described by one of a device's base address
 * registers accessible, assigning it an address if it doesn't have one, and
 * returns its CPU address (which still needs to be mapped by map_region())
 * and its size. Returns 0 if the register doesn't describe a usable memory
 * region.
 */
uintptr_t pci_enable_memory(int index, int bar_reg, uintptr_t *size);

#endif // PPC64_PCIDEV_H
