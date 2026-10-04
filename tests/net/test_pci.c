// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "pci.h"
#include <stdio.h>
static unsigned reads, writes;
uint16_t pci_config_read16(int bus, int dev, int func, int reg)
{
    reads++;
    if (bus == 2 && dev == 0 && func == 0) {
        switch (reg) {
        case 0:
            return 0x8086;
        case 2:
            return 0x100e;
        case 0x0a:
            return 0x0200;
        default:
            return 0;
        }
    }
    if (bus == 2 && dev == 2 && func <= 1) {
        switch (reg) {
        case 0:
            return 0x8086;
        case 2:
            return 0x1010;
        case 0x0a:
            return func == 1 ? 0x0100 : 0x0200;
        default:
            return 0;
        }
    }
    if (bus == 3 && dev == 0 && func == 0) {
        switch (reg) {
        case 0:
            return 0x1969;
        case 2:
            return 0x1063;
        case 0x0a:
            return 0x0200;
        default:
            return 0;
        }
    }
    if (bus == 4 && dev == 0 && func == 0) {
        switch (reg) {
        case 0:
            return 0x1969;
        case 2:
            return 0x1026;
        case 0x0a:
            return 0x0200;
        default:
            return 0;
        }
    }
    return 0xffff;
}
uint8_t pci_config_read8(int bus, int dev, int func, int reg)
{
    if (reg == 0x0e) {
        return bus == 2 && dev == 2 && func == 0 ? 0x80 : 0;
    }
    if (reg == 8) {
        if (bus == 3 && dev == 0 && func == 0) {
            return 0xc0;
        }
        if (bus == 4 && dev == 0 && func == 0) {
            return 0xb0;
        }
    }
    return 0;
}
net_driver_t net_driver_match(uint16_t vendor, uint16_t device)
{
    return vendor == 0x8086 && device != 0x100f ? NET_DRIVER_INTEL : NET_DRIVER_NONE;
}
int main(void)
{
    net_controller_t inventory[4];
    assert(net_driver_match(0x1969, 0x1063) == NET_DRIVER_NONE);
    assert(net_driver_match(0x1969, 0x1026) == NET_DRIVER_NONE);
    assert(net_pci_discover(inventory, 4) == 4);
    assert(inventory[0].id.bus == 2 && inventory[0].id.device == 0);
    assert(inventory[0].vendor == 0x8086 && inventory[0].device == 0x100e);
    assert(inventory[0].driver == NET_DRIVER_INTEL);
    assert(inventory[1].id.bus == 2 && inventory[1].id.device == 2);
    assert(inventory[1].id.function == 0);
    assert(inventory[1].driver == NET_DRIVER_INTEL);
    assert(inventory[2].id.bus == 3 && inventory[2].id.device == 0);
    assert(inventory[2].vendor == 0x1969 && inventory[2].device == 0x1063);
    assert(inventory[2].revision == 0xc0);
    assert(inventory[2].driver == NET_DRIVER_NONE);
    assert(inventory[3].id.bus == 4 && inventory[3].id.device == 0);
    assert(inventory[3].vendor == 0x1969 && inventory[3].device == 0x1026);
    assert(inventory[3].revision == 0xb0);
    assert(inventory[3].driver == NET_DRIVER_NONE);
    assert(net_pci_discover(inventory, 1) == 1);
    assert(inventory[0].device == 0x100e);
    assert(net_pci_discover(inventory, 2) == 2);
    assert(inventory[1].device == 0x1010);
    assert(net_pci_discover(inventory, 3) == 3);
    assert(inventory[2].device == 0x1063);
    unsigned before = reads;
    assert(net_pci_discover(NULL, 0) == 0);
    assert(net_pci_discover(NULL, 1) == 0);
    assert(reads == before);
    /* Device selection: one group per bus:device, functions in discovery order. */
    net_controller_t map[12];
    static const uint8_t buses[12] = {3, 3, 3, 3, 4, 7, 7, 0x0a, 0x0a, 0x41, 0x47, 0x4a};
    static const uint8_t functions[12] = {0, 1, 2, 3, 0, 0, 1, 0, 1, 0, 0, 0};
    for (unsigned i = 0; i < 12; i++) {
        map[i].id.bus = buses[i];
        map[i].id.device = 0;
        map[i].id.function = functions[i];
        map[i].driver = NET_DRIVER_INTEL;
    }
    uint32_t used = 0;
    assert(net_pci_select_device(map, 12, 1, 0, used) == 0);
    assert(net_pci_select_device(map, 12, 1, 3, used) == 3);
    assert(net_pci_select_device(map, 12, 2, 0, used) == 4);
    assert(net_pci_select_device(map, 12, 3, 1, used) == 6);
    assert(net_pci_select_device(map, 12, 4, 1, used) == 8);
    assert(net_pci_select_device(map, 12, 5, 0, used) == 9);
    assert(net_pci_select_device(map, 12, 6, 0, used) == 10);
    assert(net_pci_select_device(map, 12, 7, 0, used) == 11);
    assert(net_pci_select_device(map, 12, 0, 0, used) == 12);
    assert(net_pci_select_device(map, 12, 8, 0, used) == 12);
    assert(net_pci_select_device(map, 12, 1, 4, used) == 12);
    used = 1;
    assert(net_pci_select_device(map, 12, 1, 0, used) == 12);
    used = 0;
    map[11].driver = NET_DRIVER_NONE;
    assert(net_pci_select_device(map, 12, 7, 0, used) == 12);
    assert(reads > 0 && reads < 1024 && writes == 0);
    puts("PCI discovery: absent, multifunction, unsupported Atheros, device selection, ordering and capacity passed");
}

uint32_t pci_config_read32(int b, int d, int f, int r)
{
    return pci_config_read16(b, d, f, r);
}
void pci_config_write16(int b, int d, int f, int r, uint16_t v)
{
    (void)b;
    (void)d;
    (void)f;
    (void)r;
    (void)v;
    writes++;
}
void pci_config_write32(int b, int d, int f, int r, uint32_t v)
{
    (void)b;
    (void)d;
    (void)f;
    (void)r;
    (void)v;
    writes++;
}
void usleep(unsigned usec)
{
    (void)usec;
}
