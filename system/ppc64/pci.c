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
#include "heap.h"
#include "mmu.h"
#include "opal.h"
#include "memsize.h"
#include "unistd.h"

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

#define PCI_VENDOR_ID_REG       0x00
#define PCI_COMMAND_REG         0x04
#define PCI_STATUS_REG          0x06
#define PCI_CACHE_LINE_REG      0x0c
#define PCI_HEADER_TYPE_REG     0x0e
#define PCI_CAP_PTR_REG         0x34
#define PCI_INT_LINE_REG        0x3c
#define PCI_BRIDGE_CONTROL_REG  0x3e    // in a PCI-PCI bridge

#define PCI_STATUS_CAP_LIST     0x10
#define PCI_HEADER_TYPE_MASK    0x7f
#define PCI_HEADER_TYPE_BRIDGE  0x01
#define PCI_BRIDGE_CONTROL_RESET 0x40
#define PCI_CAP_ID_EXPRESS      0x10
#define PCI_EXP_DEVICE_CONTROL  0x08    // offsets in the PCI Express capability
#define PCI_EXP_LINK_CONTROL    0x10
#define PCI_BAR0_REG            0x10
#define PCI_BAR5_REG            0x24
#define PCI_MEM_BASE_REG        0x20    // in a PCI-PCI bridge
#define PCI_MEM_LIMIT_REG       0x22    // in a PCI-PCI bridge
#define PCI_PREF_BASE_REG       0x24    // in a PCI-PCI bridge
#define PCI_PREF_LIMIT_REG      0x26    // in a PCI-PCI bridge
#define PCI_PREF_BASE_HIGH_REG  0x28    // in a PCI-PCI bridge
#define PCI_PREF_LIMIT_HIGH_REG 0x2c    // in a PCI-PCI bridge

#define PCI_COMMAND_IO          0x1
#define PCI_COMMAND_MEMORY      0x2
#define PCI_COMMAND_MASTER      0x4

#define PCI_BAR_IO              0x1
#define PCI_BAR_TYPE_MASK       0x6
#define PCI_BAR_TYPE_64BIT      0x4
#define PCI_BAR_FLAGS_MASK      0xf

#define PCI_PREF_TYPE_MASK      0xf
#define PCI_PREF_TYPE_64BIT     0x1

#define PCI_RANGE_TYPE_MASK     0x03000000
#define PCI_RANGE_TYPE_MEM32    0x02000000

// The page size of the table that says which memory devices can access, and
// the flags in its entries.

#define DMA_PAGE_SHIFT          16
#define DMA_PAGE_SIZE           ((uint64_t)1 << DMA_PAGE_SHIFT)

#define DMA_ENTRY_READ          0x1
#define DMA_ENTRY_WRITE         0x2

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
    uint64_t    alloc_limit;    // the end of the part of mem32 we allocate from
    uint64_t    alloc_next;     // the end of the next region to be allocated
    uint64_t    alloc_floor;    // the end of the part of mem32 that was already in use
    bool        alloc_ready;    // alloc_floor has been found
    int32_t     reserved_pe;    // the group number the firmware keeps for itself, or -1
    bool        dma_tried;
    bool        dma_enabled;    // its devices can access memory
} host_bridge_t;

// The parts of a device's configuration that we put back after resetting it.

typedef struct {
    bool        valid;
    uint32_t    header[16];
    uint8_t     express_cap;    // the offset of its PCI Express capability, or 0
    uint16_t    device_control;
    uint16_t    link_control;
} saved_config_t;

// What we have learnt about a device tree node from its properties.

typedef struct {
    bool            done;
    int             index;      // the host bridge or device added for it, or -1
    bool            has_opal_id;
    uint64_t        opal_id;
    bool            has_reserved_pe;
    uint32_t        reserved_pe;
    const uint8_t  *ranges;
    uint32_t        ranges_size;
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

static saved_config_t   saved_config[MAX_DEVICES];

// The table that says which memory devices can access. It is shared by all
// the host bridges, and is allocated from the heap, so that it doesn't move
// when the program relocates itself.

static uint64_t         *dma_table      = NULL;
static uint64_t         dma_table_size  = 0;    // in bytes

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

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
    bridge->alloc_limit = (mem32.pci_addr + mem32.size) & ~(uint64_t)(BRIDGE_WINDOW_ALIGN - 1);
    bridge->alloc_next  = bridge->alloc_limit;
    bridge->alloc_floor = mem32.pci_addr;
    bridge->alloc_ready = false;
    bridge->reserved_pe = node->has_reserved_pe ? (int32_t)node->reserved_pe : -1;
    bridge->dma_tried   = false;
    bridge->dma_enabled = false;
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

    if (fdt_str_equal(name, "ibm,opal-phbid") && walk->size == 8) {
        node->has_opal_id = true;
        node->opal_id     = fdt_read64(walk->data);
    } else if (fdt_str_equal(name, "ibm,opal-reserved-pe") && walk->size == 4) {
        node->has_reserved_pe = true;
        node->reserved_pe     = fdt_read32(walk->data);
    } else if (fdt_str_equal(name, "ranges")) {
        node->ranges      = walk->data;
        node->ranges_size = walk->size;
    } else if (fdt_str_equal(name, "reg") && walk->size >= 4) {
        node->has_reg = true;
        node->reg     = fdt_read32(walk->data);
    } else if (fdt_str_equal(name, "vendor-id") && walk->size == 4) {
        node->has_vendor_id = true;
        node->vendor_id     = fdt_read32(walk->data);
    } else if (fdt_str_equal(name, "device-id") && walk->size == 4) {
        node->device_id = fdt_read32(walk->data);
    } else if (fdt_str_equal(name, "class-code") && walk->size == 4) {
        node->class_code = fdt_read32(walk->data);
    } else if (fdt_str_equal(name, "revision-id") && walk->size == 4) {
        node->revision = fdt_read32(walk->data);
    }
}

static int find_device(int virtual_bus, int dev, int func)
{
    if (dev < 0 || dev >= PCI_MAX_DEV || func < 0 || func >= PCI_MAX_FUNC) {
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

// Returns the size of the memory region described by a base address register
// whose current value is given, or 0 if it doesn't describe one. The device
// must not be responding to memory accesses when this is called.
static uint64_t probe_region_size(int index, int bar_reg, uint32_t bar)
{
    device_write(index, bar_reg, 4, 0xFFFFFFFF);
    uint32_t size_mask = device_read(index, bar_reg, 4) & ~(uint32_t)PCI_BAR_FLAGS_MASK;
    device_write(index, bar_reg, 4, bar);

    return size_mask != 0 ? (uint32_t)(~size_mask + 1) : 0;
}

// Notes that a range of PCI memory addresses is in use, if it is in the
// space a host bridge allocates from.
static void note_used_memory(host_bridge_t *bridge, uint64_t start, uint64_t end)
{
    if (start < end && start < bridge->alloc_limit && end > bridge->alloc_floor) {
        bridge->alloc_floor = end < bridge->alloc_limit ? end : bridge->alloc_limit;
    }
}

// Finds how much of a host bridge's 32-bit PCI memory space is already in
// use. Whatever ran before us may have given addresses to the devices. The
// devices we see directly are normally just PCI-PCI bridges (root ports),
// whose windows say which addresses are in use behind them.
static void find_used_memory(host_bridge_t *bridge)
{
    int host_bridge = bridge - host_bridges;

    for (int i = 0; i < num_devices; i++) {
        if (devices[i].host_bridge != host_bridge || devices[i].parent >= 0) {
            continue;
        }
        uint32_t header_type = device_read(i, PCI_HEADER_TYPE_REG, 1);
        if (header_type == 0xFF) {
            continue;
        }
        bool is_bridge = (header_type & PCI_HEADER_TYPE_MASK) == PCI_HEADER_TYPE_BRIDGE;
        if (is_bridge) {
            uint64_t start = (uint64_t)(device_read(i, PCI_MEM_BASE_REG,  2) & 0xfff0) << 16;
            uint64_t last  = (uint64_t)(device_read(i, PCI_MEM_LIMIT_REG, 2) & 0xfff0) << 16 | 0xfffff;
            note_used_memory(bridge, start, last + 1);

            uint32_t pref_base  = device_read(i, PCI_PREF_BASE_REG,  2);
            uint32_t pref_limit = device_read(i, PCI_PREF_LIMIT_REG, 2);
            start = (uint64_t)(pref_base  & 0xfff0) << 16;
            last  = (uint64_t)(pref_limit & 0xfff0) << 16 | 0xfffff;
            if ((pref_base & PCI_PREF_TYPE_MASK) == PCI_PREF_TYPE_64BIT) {
                start |= (uint64_t)device_read(i, PCI_PREF_BASE_HIGH_REG,  4) << 32;
                last  |= (uint64_t)device_read(i, PCI_PREF_LIMIT_HIGH_REG, 4) << 32;
            }
            note_used_memory(bridge, start, last + 1);
        }

        // Its own regions.
        uint32_t command = device_read(i, PCI_COMMAND_REG, 2);
        int last_bar_reg = is_bridge ? PCI_BAR0_REG + 4 : PCI_BAR5_REG;
        for (int bar_reg = PCI_BAR0_REG; bar_reg <= last_bar_reg; bar_reg += 4) {
            uint32_t bar = device_read(i, bar_reg, 4);
            if (bar == 0xFFFFFFFF || (bar & PCI_BAR_IO)) {
                continue;
            }
            bool is_64bit = (bar & PCI_BAR_TYPE_MASK) == PCI_BAR_TYPE_64BIT;
            uint64_t addr = bar & ~(uint32_t)PCI_BAR_FLAGS_MASK;
            if (is_64bit && bar_reg < last_bar_reg) {
                addr |= (uint64_t)device_read(i, bar_reg + 4, 4) << 32;
            }
            if (addr != 0) {
                device_write(i, PCI_COMMAND_REG, 2, command & ~(uint32_t)(PCI_COMMAND_IO | PCI_COMMAND_MEMORY));
                note_used_memory(bridge, addr, addr + probe_region_size(i, bar_reg, bar));
                device_write(i, PCI_COMMAND_REG, 2, command);
            }
            if (is_64bit) {
                bar_reg += 4;
            }
        }
    }
    bridge->alloc_ready = true;
}

// Allocates a region of a host bridge's 32-bit PCI memory space. We work
// down from the top, and stop at the highest address that was already in
// use. Each region is made up of whole bridge windows, so that the PCI-PCI
// bridges on the way to one device needn't pass on another's addresses.
static uint64_t alloc_memory(host_bridge_t *bridge, uint64_t size)
{
    if (!bridge->alloc_ready) {
        find_used_memory(bridge);
    }
    if (size == 0 || (size & (size - 1)) != 0) {
        return 0;
    }
    if (size < BRIDGE_WINDOW_ALIGN) {
        size = BRIDGE_WINDOW_ALIGN;
    }
    if (size > bridge->alloc_next) {
        return 0;
    }
    uint64_t addr = (bridge->alloc_next - size) & ~(size - 1);
    if (addr < bridge->alloc_floor || addr == 0) {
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

    uint64_t region_start = pci_addr & ~(uint64_t)(BRIDGE_WINDOW_ALIGN - 1);
    uint64_t region_last  = (pci_addr + size - 1) | (BRIDGE_WINDOW_ALIGN - 1);

    for (int bridge = devices[index].parent; bridge >= 0; bridge = devices[bridge].parent) {
        uint64_t window_start = (uint64_t)(device_read(bridge, PCI_MEM_BASE_REG,  2) & 0xfff0) << 16;
        uint64_t window_last  = (uint64_t)(device_read(bridge, PCI_MEM_LIMIT_REG, 2) & 0xfff0) << 16 | 0xfffff;
        if (window_start > window_last || window_start < host_bridge->mem32.pci_addr) {
            // It had no window, so give it one that is just the region. A
            // window that starts below the 32-bit memory space counts as
            // none: a bridge that has been reset has one at address 0, and
            // making that bigger would have the bridge keep to itself the
            // addresses its devices use to access memory.
            window_start = region_start;
            window_last  = region_last;
        } else if (region_start < window_start || region_last > window_last) {
            // A bridge has only one window, so make the one it had bigger.
            // If another bridge beside this one has a window in between,
            // they now overlap, which we have no way to avoid.
            if (region_start < window_start) {
                window_start = region_start;
            }
            if (region_last > window_last) {
                window_last = region_last;
            }
        } else {
            window_start = 0;
            window_last  = 0;
        }
        if (window_last != 0) {
            device_write(bridge, PCI_MEM_BASE_REG,  2, (window_start >> 16) & 0xfff0);
            device_write(bridge, PCI_MEM_LIMIT_REG, 2, (window_last  >> 16) & 0xfff0);
        }
        // A bridge that has been reset has its other window, the one for
        // prefetchable memory, at address 0 too. Close it, for the reason
        // given above. One that the firmware set up is left as it is.
        uint32_t pref_base  = device_read(bridge, PCI_PREF_BASE_REG,  2);
        uint32_t pref_limit = device_read(bridge, PCI_PREF_LIMIT_REG, 2);
        uint64_t pref_start = (uint64_t)(pref_base  & 0xfff0) << 16;
        uint64_t pref_last  = (uint64_t)(pref_limit & 0xfff0) << 16 | 0xfffff;
        if ((pref_base & PCI_PREF_TYPE_MASK) == PCI_PREF_TYPE_64BIT) {
            pref_start |= (uint64_t)device_read(bridge, PCI_PREF_BASE_HIGH_REG,  4) << 32;
            pref_last  |= (uint64_t)device_read(bridge, PCI_PREF_LIMIT_HIGH_REG, 4) << 32;
        }
        if (pref_start <= pref_last && pref_start < host_bridge->mem32.pci_addr) {
            // A base above the limit means no window.
            device_write(bridge, PCI_PREF_BASE_REG,  2, 0xfff0);
            device_write(bridge, PCI_PREF_LIMIT_REG, 2, 0x0000);
            if ((pref_base & PCI_PREF_TYPE_MASK) == PCI_PREF_TYPE_64BIT) {
                device_write(bridge, PCI_PREF_BASE_HIGH_REG,  4, 0);
                device_write(bridge, PCI_PREF_LIMIT_HIGH_REG, 4, 0);
            }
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
    uint64_t region_size = probe_region_size(index, bar_reg, bar);

    bool usable = region_size != 0;
    if (wanted_size > region_size) {
        region_size = wanted_size;
    }

    // The region needs an address if it has none, and a new one if the one
    // it has isn't in the 32-bit memory space. Whatever ran before us may
    // have put it in the host bridge's 64-bit memory space, which can't be
    // used after the reset of the host bridge's tables in enable_dma().
    uint64_t pci_addr = (uint64_t)bar_high << 32 | (bar & ~(uint32_t)PCI_BAR_FLAGS_MASK);
    uint64_t cpu_addr = 0;
    if (usable && (pci_addr == 0 || reassign || !translate(&host_bridge->mem32, pci_addr, region_size, &cpu_addr))) {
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
        } else {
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

// Allows the devices behind a host bridge to access the RAM whose address is
// below the start of the host bridge's 32-bit PCI memory space, which is the
// first 2GB on the machines we know. PCI addresses in that range are then
// the same as CPU addresses. The heap must be within it: see heap_init().
//
// A host bridge puts its devices into groups (partitionable endpoints), and
// holds a description of the memory each group may access. Whatever ran
// before us may have set those up for its own purposes, so we start by
// returning them to their initial state. We then put all the devices in one
// group. One group number is kept by the firmware, to mean a device that
// hasn't been put in a group: like Linux, we use the number next to it.
static int dma_pe(const host_bridge_t *bridge)
{
    return bridge->reserved_pe > 0 ? bridge->reserved_pe - 1 : 1;
}

static bool create_dma_table(uint64_t memory_size)
{
    uint64_t num_entries = memory_size >> DMA_PAGE_SHIFT;
    uint64_t size = PAGE_SIZE;
    while (size < num_entries * sizeof(uint64_t)) {
        size <<= 1;
    }
    uintptr_t addr = heap_alloc(HEAP_TYPE_HM_1, size, size);
    if (addr == 0) {
        return false;
    }
    dma_table      = (uint64_t *)addr;
    dma_table_size = size;
    for (uint64_t i = 0; i < size / sizeof(uint64_t); i++) {
        dma_table[i] = i < num_entries ? __builtin_bswap64(i << DMA_PAGE_SHIFT | DMA_ENTRY_READ | DMA_ENTRY_WRITE) : 0;
    }
    __asm__ __volatile__ ("sync" : : : "memory");
    return true;
}

static bool enable_dma(host_bridge_t *bridge)
{
    if (!bridge->dma_tried) {
        bridge->dma_tried = true;

        uint64_t memory_size = bridge->mem32.pci_addr & ~(DMA_PAGE_SIZE - 1);
        if (bridge->reserved_pe < 0 || memory_size == 0) {
            return false;
        }
        if (dma_table == NULL && !create_dma_table(memory_size)) {
            return false;
        }
        if (memory_size > (dma_table_size / sizeof(uint64_t)) << DMA_PAGE_SHIFT) {
            return false;
        }
        if (opal_pci_reset_tables(bridge->opal_id) && opal_pci_set_pe_all(bridge->opal_id, dma_pe(bridge))) {
            bridge->dma_enabled = opal_pci_map_dma_window(bridge->opal_id, dma_pe(bridge), (uintptr_t)dma_table,
                                                          dma_table_size, DMA_PAGE_SIZE);
        }
    }
    return bridge->dma_enabled;
}

// Makes sure that every PCI-PCI bridge between a device and its host bridge
// passes on the device's accesses to memory.
static void enable_bridges_bus_master(int index)
{
    for (int bridge = devices[index].parent; bridge >= 0; bridge = devices[bridge].parent) {
        uint32_t command = device_read(bridge, PCI_COMMAND_REG, 2);
        if (~command & PCI_COMMAND_MASTER) {
            device_write(bridge, PCI_COMMAND_REG, 2, command | PCI_COMMAND_MASTER);
        }
    }
}

static void save_config(int index)
{
    saved_config_t *saved = &saved_config[index];

    for (int i = 0; i < 16; i++) {
        saved->header[i] = device_read(index, i * 4, 4);
    }
    saved->valid       = saved->header[0] != 0xFFFFFFFF;
    saved->express_cap = 0;
    if (saved->valid && (saved->header[1] >> 16 & PCI_STATUS_CAP_LIST)) {
        uint8_t cap = saved->header[PCI_CAP_PTR_REG / 4] & 0xfc;
        for (int i = 0; i < 48 && cap >= 0x40; i++) {
            uint32_t cap_header = device_read(index, cap, 2);
            if ((cap_header & 0xff) == PCI_CAP_ID_EXPRESS) {
                saved->express_cap    = cap;
                saved->device_control = device_read(index, cap + PCI_EXP_DEVICE_CONTROL, 2);
                saved->link_control   = device_read(index, cap + PCI_EXP_LINK_CONTROL,   2);
                break;
            }
            cap = (cap_header >> 8) & 0xfc;
        }
    }
}

static void restore_config(int index)
{
    const saved_config_t *saved = &saved_config[index];
    if (!saved->valid) {
        return;
    }
    bool is_bridge = (saved->header[PCI_HEADER_TYPE_REG / 4] >> 16 & PCI_HEADER_TYPE_MASK) == PCI_HEADER_TYPE_BRIDGE;

    // The registers we skip, or only write half of, hold status bits that
    // are cleared by writing to them, or start a self test.
    device_write(index, PCI_CACHE_LINE_REG, 2, saved->header[PCI_CACHE_LINE_REG / 4] & 0xffff);
    for (int reg = PCI_BAR0_REG; reg <= 0x30; reg += 4) {
        if (is_bridge && reg == 0x1c) {
            device_write(index, reg, 2, saved->header[reg / 4] & 0xffff);
        } else {
            device_write(index, reg, 4, saved->header[reg / 4]);
        }
    }
    device_write(index, PCI_INT_LINE_REG, 1, saved->header[PCI_INT_LINE_REG / 4] & 0xff);
    if (is_bridge) {
        device_write(index, PCI_BRIDGE_CONTROL_REG, 2, saved->header[PCI_INT_LINE_REG / 4] >> 16 & ~(uint32_t)PCI_BRIDGE_CONTROL_RESET);
    }
    if (saved->express_cap != 0) {
        device_write(index, saved->express_cap + PCI_EXP_DEVICE_CONTROL, 2, saved->device_control);
        device_write(index, saved->express_cap + PCI_EXP_LINK_CONTROL,   2, saved->link_control);
    }
    device_write(index, PCI_COMMAND_REG, 2, saved->header[PCI_COMMAND_REG / 4] & 0xffff);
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

uintptr_t pci_prepare_device(int bus, int dev, int func, int bar_reg)
{
    // Device memory can't be accessed in real mode, so don't change anything.
    if (!mmu_is_enabled()) {
        return 0;
    }
    int index = find_device(bus, dev, func);
    if (index < 0 || !enable_dma(&host_bridges[devices[index].host_bridge])) {
        return 0;
    }
    enable_bridges_bus_master(index);
    return enable_memory(index, bar_reg, 0, false, NULL);
}

bool pci_reset_slot(int bus, int dev, int func)
{
    int index = find_device(bus, dev, func);
    if (index < 0) {
        return false;
    }
    int host_bridge = devices[index].host_bridge;
    host_bridge_t *bridge = &host_bridges[host_bridge];

    // The reset is of everything behind the host bridge. The host bridge's
    // own bridge device (which has no parent) isn't affected.
    for (int i = 0; i < num_devices; i++) {
        saved_config[i].valid = false;
        if (devices[i].host_bridge == host_bridge && devices[i].parent >= 0) {
            save_config(i);
        }
    }

    if (!opal_pci_reset_slot(bridge->opal_id)) {
        return false;
    }

    // Devices must be given 100ms after a reset before they are accessed,
    // and may take up to a second to respond. Our list has each bridge
    // before the devices behind it, so restoring in order makes each device
    // reachable before we come to it.
    usleep(100 * 1000);
    for (int i = 0; i < num_devices; i++) {
        if (saved_config[i].valid) {
            for (int tries = 0; tries < 100 && (device_read(i, PCI_VENDOR_ID_REG, 2) & 0xffff) != devices[i].vendor_id; tries++) {
                usleep(10 * 1000);
            }
            restore_config(i);
        }
    }

    // The reset may have been recorded as an error, which stops the devices
    // being used. Setting up their access to memory again clears that.
    bool dma_was_enabled = bridge->dma_enabled;
    bridge->dma_tried   = false;
    bridge->dma_enabled = false;
    if (dma_was_enabled && !enable_dma(bridge)) {
        return false;
    }

    return (device_read(index, PCI_VENDOR_ID_REG, 2) & 0xffff) == devices[index].vendor_id;
}

void lpc_outb(uint8_t cmd __attribute__((unused)), uint8_t data __attribute__((unused)))
{
}

uint8_t lpc_inb(uint8_t reg __attribute__((unused)))
{
    return 0xFF;
}
