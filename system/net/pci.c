// SPDX-License-Identifier: GPL-2.0-only

#include "net_internal.h"
#include "pci.h"
#include "../pci.h"

/* Ordered enumeration of all Ethernet controllers, read-only. */
size_t net_pci_discover(net_controller_t *controllers, size_t capacity)
{
    if (!controllers || !capacity) {
        return 0;
    }
    size_t count = 0;
    for (int bus = 0; bus < PCI_MAX_BUS; bus++) {
        for (int dev = 0; dev < PCI_MAX_DEV; dev++) {
            uint16_t vendor = pci_config_read16(bus, dev, 0, PCI_VID_REG);
            if (vendor == 0xffff || vendor == 0) {
                continue;
            }
            int functions = (pci_config_read8(bus, dev, 0, PCI_HEADER_REG) & 0x80) ? 8 : 1;
            for (int func = 0; func < functions; func++) {
                /* Stops at capacity and returns the number written. */
                if (count == capacity) {
                    continue;
                }
                if (func != 0) {
                    vendor = pci_config_read16(bus, dev, func, PCI_VID_REG);
                    if (vendor == 0xffff || vendor == 0) {
                        continue;
                    }
                }
                if (pci_config_read16(bus, dev, func, PCI_CLASS_REG) != 0x0200) { // Ethernet controller.
                    continue;
                }
                if ((pci_config_read8(bus, dev, func, PCI_HEADER_REG) & 0x7f) != 0) {
                    continue;
                }
                uint16_t device = pci_config_read16(bus, dev, func, PCI_DID_REG);
                net_driver_t driver = net_driver_match(vendor, device);
                controllers[count] = (net_controller_t){.id = {.bus = bus, .device = dev, .function = func},
                                                        .vendor = vendor,
                                                        .device = device,
                                                        .revision = pci_config_read8(bus, dev, func, PCI_REVISION_REG),
                                                        .driver = driver};
                count++;
            }
        }
    }
    return count;
}

size_t net_pci_select_device(const net_controller_t *controllers, size_t count,
                             unsigned device_index, unsigned function_index,
                             uint32_t used)
{
    if (!controllers || !count || !device_index) {
        return count;
    }
    int last_bus = -1, last_device = -1;
    unsigned group = 0, function = 0;
    for (size_t i = 0; i < count; i++) {
        if (controllers[i].id.bus != last_bus || controllers[i].id.device != last_device) {
            last_bus = controllers[i].id.bus;
            last_device = controllers[i].id.device;
            group++;
            function = 0;
            if (group > device_index) {
                break;
            }
        }
        if (group < device_index) {
            continue;
        }
        if (function == function_index) {
            if (i < NET_MAX_CONTROLLERS && controllers[i].driver != NET_DRIVER_NONE &&
                !(used & (UINT32_C(1) << i))) {
                return i;
            }
            return count;
        }
        function++;
    }
    return count;
}
