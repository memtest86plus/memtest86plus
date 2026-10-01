// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) PCI access. See pci.h and pcidev.h.
//
// On OpenPOWER machines the PCI configuration space can only be reached
// through firmware (OPAL) calls. There are several host bridges, each with
// its own set of bus numbers. Reading the configuration space of a device
// that doesn't exist can make the host bridge isolate part of the bus, so we
// don't probe: the firmware has already done that, and lists every device it
// found in the device tree. We take our list of devices from there.
//
// The architecture independent interface identifies a device by its bus,
// device, and function numbers alone. To fit, we give each bus behind each
// host bridge that has a device on it a "virtual" bus number, and use those
// in that interface.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fdt.h"
#include "opal.h"

#include "pci.h"
#include "pcidev.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define MAX_HOST_BRIDGES        32
#define MAX_DEVICES             256

// The deepest device tree node we look at. PCI devices are found below the
// host bridge nodes, which are children of the root node.

#define DEPTH_HOST_BRIDGE       1
#define MAX_DEPTH               15

#define PCI_COMMAND_REG         0x04
#define PCI_BAR0_REG            0x10
#define PCI_BAR5_REG            0x24
#define PCI_MEM_BASE_REG        0x20    // in a PCI-PCI bridge
#define PCI_MEM_LIMIT_REG       0x22    // in a PCI-PCI bridge

#define PCI_COMMAND_IO          0x1
#define PCI_COMMAND_MEMORY      0x2
#define PCI_COMMAND_MASTER      0x4

#define PCI_BAR_IO              0x1
#define PCI_BAR_TYPE_MASK       0x6
#define PCI_BAR_TYPE_64BIT      0x4
#define PCI_BAR_FLAGS_MASK      0xf

#define PCI_RANGE_TYPE_MASK     0x03000000
#define PCI_RANGE_TYPE_MEM32    0x02000000

#define BRIDGE_WINDOW_ALIGN     0x100000

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

// A window from CPU addresses onto PCI memory addresses.

typedef struct {
    uint64_t    pci_addr;
    uint64_t    cpu_addr;
    uint64_t    size;
} window_t;

typedef struct {
    uint64_t    opal_id;
    window_t    mem32;
    window_t    mem64;
    uint64_t    alloc_limit;    // the end of the part of mem32 we allocate from
    uint64_t    alloc_next;     // the end of the next region to be allocated
} host_bridge_t;

// What we have learnt about a device tree node from its properties.

typedef struct {
    bool            done;
    int             index;      // the host bridge or device added for it, or -1
    bool            has_opal_id;
    uint64_t        opal_id;
    const uint8_t  *ranges;
    uint32_t        ranges_size;
    window_t        mem64;
    bool            has_reg;
    uint32_t        reg;
    bool            has_vendor_id;
    uint32_t        vendor_id;
    uint32_t        device_id;
    uint32_t        class_code;
    uint32_t        revision;
} node_info_t;

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static host_bridge_t    host_bridges[MAX_HOST_BRIDGES];
static int              num_host_bridges = 0;

static pci_device_t     devices[MAX_DEVICES];
static int              num_devices = 0;

static int              num_virtual_buses = 0;

// The architecture independent drivers (which use the pci.h functions to
// find their devices) expect a device's PCI memory address to be its CPU
// address, and to be able to give a device the addresses of buffers in RAM.
// Neither is true here yet, so we hide all the devices from them.

static const bool       generic_access = false;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static bool str_equal(const char *s1, const char *s2)
{
    while (*s1 != '\0' && *s1 == *s2) {
        s1++;
        s2++;
    }
    return *s1 == *s2;
}

static int add_host_bridge(const node_info_t *node)
{
    if (!node->has_opal_id || num_host_bridges == MAX_HOST_BRIDGES) {
        return -1;
    }

    // Each entry in the ranges property is a PCI address (3 cells, the
    // first giving the address space), a CPU address (2 cells) and a size
    // (2 cells). We want the 32-bit memory space.
    window_t mem32 = { 0, 0, 0 };
    for (uint32_t offset = 0; offset + 28 <= node->ranges_size; offset += 28) {
        const uint8_t *entry = node->ranges + offset;
        if ((fdt_read32(entry) & PCI_RANGE_TYPE_MASK) == PCI_RANGE_TYPE_MEM32) {
            mem32.pci_addr = fdt_read64(entry + 4);
            mem32.cpu_addr = fdt_read64(entry + 12);
            mem32.size     = fdt_read64(entry + 20);
            break;
        }
    }

    host_bridge_t *bridge = &host_bridges[num_host_bridges];
    bridge->opal_id     = node->opal_id;
    bridge->mem32       = mem32;
    bridge->mem64       = node->mem64;
    bridge->alloc_limit = (mem32.pci_addr + mem32.size) & ~(uint64_t)(BRIDGE_WINDOW_ALIGN - 1);
    bridge->alloc_next  = bridge->alloc_limit;
    return num_host_bridges++;
}

static int add_device(const node_info_t *node, int host_bridge, int parent)
{
    if (!node->has_reg || !node->has_vendor_id || num_devices == MAX_DEVICES) {
        return -1;
    }

    uint8_t bus   = node->reg >> 16;
    uint8_t devfn = node->reg >> 8;

    int virtual_bus = -1;
    for (int i = 0; i < num_devices; i++) {
        if (devices[i].host_bridge == host_bridge && devices[i].bus == bus) {
            virtual_bus = devices[i].virtual_bus;
            break;
        }
    }
    if (virtual_bus < 0) {
        if (num_virtual_buses == PCI_MAX_BUS) {
            return -1;
        }
        virtual_bus = num_virtual_buses++;
    }

    pci_device_t *device = &devices[num_devices];
    device->host_bridge = host_bridge;
    device->bus         = bus;
    device->devfn       = devfn;
    device->virtual_bus = virtual_bus;
    device->parent      = parent;
    device->vendor_id   = node->vendor_id;
    device->device_id   = node->device_id;
    device->class_code  = node->class_code;
    device->revision    = node->revision;
    return num_devices++;
}

// Called when we have seen all the properties of a node, which is before we
// see any of its children.
static void finish_node(node_info_t node[], int depth)
{
    node_info_t *this = &node[depth];
    if (this->done) {
        return;
    }
    this->done = true;

    if (depth == DEPTH_HOST_BRIDGE) {
        this->index = add_host_bridge(this);
    } else if (depth > DEPTH_HOST_BRIDGE && node[depth - 1].index >= 0) {
        int parent = depth == DEPTH_HOST_BRIDGE + 1 ? -1 : node[depth - 1].index;
        this->index = add_device(this, node[DEPTH_HOST_BRIDGE].index, parent);
    }
}

static void handle_property(const fdt_walk_t *walk, node_info_t *node)
{
    const char *name = walk->name;

    if (str_equal(name, "ibm,opal-phbid") && walk->size == 8) {
        node->has_opal_id = true;
        node->opal_id     = fdt_read64(walk->data);
    } else if (str_equal(name, "ranges")) {
        node->ranges      = walk->data;
        node->ranges_size = walk->size;
    } else if (str_equal(name, "ibm,opal-m64-window") && walk->size == 24) {
        node->mem64.pci_addr = fdt_read64(walk->data);
        node->mem64.cpu_addr = fdt_read64(walk->data + 8);
        node->mem64.size     = fdt_read64(walk->data + 16);
    } else if (str_equal(name, "reg") && walk->size >= 4) {
        node->has_reg = true;
        node->reg     = fdt_read32(walk->data);
    } else if (str_equal(name, "vendor-id") && walk->size == 4) {
        node->has_vendor_id = true;
        node->vendor_id     = fdt_read32(walk->data);
    } else if (str_equal(name, "device-id") && walk->size == 4) {
        node->device_id = fdt_read32(walk->data);
    } else if (str_equal(name, "class-code") && walk->size == 4) {
        node->class_code = fdt_read32(walk->data);
    } else if (str_equal(name, "revision-id") && walk->size == 4) {
        node->revision = fdt_read32(walk->data);
    }
}

static int find_device(int virtual_bus, int dev, int func)
{
    if (!generic_access || dev < 0 || dev >= PCI_MAX_DEV || func < 0 || func >= PCI_MAX_FUNC) {
        return -1;
    }
    for (int i = 0; i < num_devices; i++) {
        if (devices[i].virtual_bus == virtual_bus && devices[i].devfn == (dev << 3 | func)) {
            return i;
        }
    }
    return -1;
}

static uint32_t device_read(int index, int reg, int size)
{
    const pci_device_t *device = &devices[index];
    return opal_pci_config_read(host_bridges[device->host_bridge].opal_id, device->bus << 8 | device->devfn, reg, size);
}

static void device_write(int index, int reg, int size, uint32_t value)
{
    const pci_device_t *device = &devices[index];
    opal_pci_config_write(host_bridges[device->host_bridge].opal_id, device->bus << 8 | device->devfn, reg, size, value);
}

static uint32_t config_read(int bus, int dev, int func, int reg, int size)
{
    int index = find_device(bus, dev, func);
    if (index < 0) {
        return 0xFFFFFFFF;
    }
    return device_read(index, reg, size);
}

static void config_write(int bus, int dev, int func, int reg, int size, uint32_t value)
{
    int index = find_device(bus, dev, func);
    if (index >= 0) {
        device_write(index, reg, size, value);
    }
}

static bool translate(const window_t *window, uint64_t pci_addr, uint64_t size, uint64_t *cpu_addr)
{
    if (pci_addr < window->pci_addr || size > window->size || pci_addr - window->pci_addr > window->size - size) {
        return false;
    }
    *cpu_addr = window->cpu_addr + (pci_addr - window->pci_addr);
    return true;
}

// Allocates a region of a host bridge's 32-bit PCI memory space. We work
// down from the top, as any regions that are already in use will have been
// allocated from the bottom.
static uint64_t alloc_memory(host_bridge_t *bridge, uint64_t size)
{
    if (size == 0 || (size & (size - 1)) != 0 || size > bridge->alloc_next) {
        return 0;
    }
    uint64_t addr = (bridge->alloc_next - size) & ~(size - 1);
    if (addr < bridge->mem32.pci_addr || addr == 0) {
        return 0;
    }
    bridge->alloc_next = addr;
    return addr;
}

// Makes sure that every PCI-PCI bridge between a device and its host bridge
// passes on accesses to the given region of 32-bit PCI memory space.
static void open_bridges(int index, uint64_t pci_addr, uint64_t size)
{
    const host_bridge_t *host_bridge = &host_bridges[devices[index].host_bridge];

    for (int bridge = devices[index].parent; bridge >= 0; bridge = devices[bridge].parent) {
        uint64_t window_start = (uint64_t)(device_read(bridge, PCI_MEM_BASE_REG,  2) & 0xfff0) << 16;
        uint64_t window_end   = (uint64_t)(device_read(bridge, PCI_MEM_LIMIT_REG, 2) & 0xfff0) << 16 | 0xfffff;
        if (window_start > window_end || pci_addr < window_start || pci_addr + size - 1 > window_end) {
            // Open it up to the whole of the space we allocate from. Any
            // window it already had will have been within that.
            device_write(bridge, PCI_MEM_BASE_REG,  2, (host_bridge->mem32.pci_addr >> 16) & 0xfff0);
            device_write(bridge, PCI_MEM_LIMIT_REG, 2, ((host_bridge->alloc_limit - 1) >> 16) & 0xfff0);
        }
        uint32_t command = device_read(bridge, PCI_COMMAND_REG, 2);
        device_write(bridge, PCI_COMMAND_REG, 2, command | PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);
    }
}

static uintptr_t enable_memory(int index, int bar_reg, uintptr_t wanted_size, bool reassign, uintptr_t *size)
{
    if (index < 0 || index >= num_devices || bar_reg < PCI_BAR0_REG || bar_reg > PCI_BAR5_REG) {
        return 0;
    }
    host_bridge_t *host_bridge = &host_bridges[devices[index].host_bridge];

    uint32_t bar = device_read(index, bar_reg, 4);
    if (bar == 0xFFFFFFFF || (bar & PCI_BAR_IO)) {
        return 0;
    }
    bool is_64bit = (bar & PCI_BAR_TYPE_MASK) == PCI_BAR_TYPE_64BIT;
    if (is_64bit && bar_reg == PCI_BAR5_REG) {
        return 0;
    }
    uint32_t bar_high = is_64bit ? device_read(index, bar_reg + 4, 4) : 0;

    // Find the size of the region, with the device not responding to
    // memory accesses while its address is changed.
    uint32_t command = device_read(index, PCI_COMMAND_REG, 2);
    device_write(index, PCI_COMMAND_REG, 2, command & ~(uint32_t)(PCI_COMMAND_IO | PCI_COMMAND_MEMORY));
    device_write(index, bar_reg, 4, 0xFFFFFFFF);
    uint32_t size_mask = device_read(index, bar_reg, 4) & ~(uint32_t)PCI_BAR_FLAGS_MASK;
    device_write(index, bar_reg, 4, bar);

    uint64_t region_size = (uint32_t)(~size_mask + 1);
    if (wanted_size > region_size) {
        region_size = wanted_size;
    }

    uint64_t pci_addr = (uint64_t)bar_high << 32 | (bar & ~(uint32_t)PCI_BAR_FLAGS_MASK);
    uint64_t cpu_addr = 0;
    bool usable = size_mask != 0;
    if (usable && (pci_addr == 0 || reassign)) {
        pci_addr = alloc_memory(host_bridge, region_size);
        if (pci_addr != 0) {
            device_write(index, bar_reg, 4, pci_addr | (bar & PCI_BAR_FLAGS_MASK));
            if (is_64bit) {
                device_write(index, bar_reg + 4, 4, 0);
            }
        } else {
            usable = false;
        }
    }
    if (usable) {
        if (translate(&host_bridge->mem32, pci_addr, region_size, &cpu_addr)) {
            open_bridges(index, pci_addr, region_size);
        } else if (!translate(&host_bridge->mem64, pci_addr, region_size, &cpu_addr)) {
            usable = false;
        }
    }
    if (!usable) {
        device_write(index, PCI_COMMAND_REG, 2, command);
        return 0;
    }

    device_write(index, PCI_COMMAND_REG, 2, command | PCI_COMMAND_MEMORY);

    if (size != NULL) {
        *size = region_size;
    }
    return cpu_addr;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void pci_scan_device_tree(const void *fdt)
{
    static const node_info_t empty_node = { .index = -1 };

    node_info_t node[MAX_DEPTH + 1];

    num_host_bridges  = 0;
    num_devices       = 0;
    num_virtual_buses = 0;

    if (!fdt_is_valid(fdt)) {
        return;
    }

    fdt_walk_t walk;
    fdt_begin(&walk, fdt);

    int depth = -1;
    while (true) {
        switch (fdt_next(&walk)) {
          case FDT_ITEM_BEGIN_NODE:
            if (depth >= DEPTH_HOST_BRIDGE && depth <= MAX_DEPTH) {
                finish_node(node, depth);
            }
            depth++;
            if (depth <= MAX_DEPTH) {
                node[depth] = empty_node;
            }
            break;
          case FDT_ITEM_PROPERTY:
            if (depth >= DEPTH_HOST_BRIDGE && depth <= MAX_DEPTH) {
                handle_property(&walk, &node[depth]);
            }
            break;
          case FDT_ITEM_END_NODE:
            if (depth >= DEPTH_HOST_BRIDGE && depth <= MAX_DEPTH) {
                finish_node(node, depth);
            }
            depth--;
            if (depth < -1) {
                return;
            }
            break;
          default:
            return;
        }
    }
}

int pci_num_devices(void)
{
    return num_devices;
}

const pci_device_t *pci_device(int index)
{
    return &devices[index];
}

uintptr_t pci_enable_memory(int index, int bar_reg, uintptr_t *size)
{
    return enable_memory(index, bar_reg, 0, false, size);
}

void pci_init(void)
{
    // The device tree was scanned by the platform set-up code.
}

uint8_t pci_config_read8(int bus, int dev, int func, int reg)
{
    return config_read(bus, dev, func, reg, 1);
}

uint16_t pci_config_read16(int bus, int dev, int func, int reg)
{
    return config_read(bus, dev, func, reg, 2);
}

uint32_t pci_config_read32(int bus, int dev, int func, int reg)
{
    return config_read(bus, dev, func, reg, 4);
}

void pci_config_write8(int bus, int dev, int func, int reg, uint8_t value)
{
    config_write(bus, dev, func, reg, 1, value);
}

void pci_config_write16(int bus, int dev, int func, int reg, uint16_t value)
{
    config_write(bus, dev, func, reg, 2, value);
}

void pci_config_write32(int bus, int dev, int func, int reg, uint32_t value)
{
    config_write(bus, dev, func, reg, 4, value);
}

uintptr_t pci_alloc_mmio(int bus, int dev, int func, int bar_reg, uintptr_t size)
{
    return enable_memory(find_device(bus, dev, func), bar_reg, size, true, NULL);
}

void lpc_outb(uint8_t cmd __attribute__((unused)), uint8_t data __attribute__((unused)))
{
}

uint8_t lpc_inb(uint8_t reg __attribute__((unused)))
{
    return 0xFF;
}
