// SPDX-License-Identifier: GPL-2.0
//
// Platform set-up for OpenPOWER machines. See fdtsetup.h.
//
// The firmware (skiboot) or kexec passes us a flattened device tree. We
// collect what we need from it here, once, and present the memory map and
// command line to the rest of the program as Linux-style boot parameters, as
// the EFI set-up code does on other architectures.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boot.h"
#include "bootparams.h"

#include "memsize.h"

#include "dtscan.h"
#include "fdt.h"
#include "mmu.h"
#include "opal.h"
#include "pcidev.h"
#include "registers.h"

#include "fdtsetup.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// The memory map we build can't hold more ranges than this.

#define MAX_RAM_RANGES          E820_MAP_SIZE
#define MAX_RESERVED_RANGES     96

#define MAX_CMD_LINE_LENGTH     1024

// The exception vectors (and the code we install there) live at fixed
// addresses at the start of memory, so never test it.

#define LOW_RESERVED_SIZE       0x10000

#define DEFAULT_TIMEBASE_HZ     512000000

// The tree depths of the nodes we are interested in.

#define DEPTH_ROOT              0
#define DEPTH_CHILD             1
#define DEPTH_GRANDCHILD        2
#define MAX_DEPTH               DEPTH_GRANDCHILD

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

typedef struct {
    uint64_t    start;
    uint64_t    end;
} range_t;

// What we have learnt about a node from its properties.

typedef struct {
    const char     *name;
    const char     *device_type;
    const uint8_t  *reg;
    uint32_t        reg_size;
    const uint8_t  *servers;
    uint32_t        servers_size;
    const uint8_t  *reserved;
    uint32_t        reserved_size;
    int             address_cells;
    int             size_cells;
    uint64_t        timebase_hz;
    uint64_t        clock_hz;
    uint32_t        d_cache_size;
    uint32_t        cache_level;
    bool            has_chip_id;
    uint32_t        chip_id;
} node_info_t;

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

fdt_platform_t fdt_platform;

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static boot_params_t boot_params;

static char     cmd_line[MAX_CMD_LINE_LENGTH];

static range_t  ram_ranges[MAX_RAM_RANGES];
static int      num_ram_ranges;

static range_t  reserved_ranges[MAX_RESERVED_RANGES];
static int      num_reserved_ranges;

static bool     reserved_ranges_overflow;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static bool str_equal(const char *s1, const char *s2)
{
    if (s1 == NULL || s2 == NULL) {
        return false;
    }
    while (*s1 != '\0' && *s1 == *s2) {
        s1++;
        s2++;
    }
    return *s1 == *s2;
}

static void add_ram_range(uint64_t addr, uint64_t size)
{
    if (size == 0 || addr + size < addr) {
        return;
    }
    if (num_ram_ranges == MAX_RAM_RANGES) {
        fdt_platform.memory_truncated = true;
        return;
    }
    ram_ranges[num_ram_ranges].start = addr;
    ram_ranges[num_ram_ranges].end   = addr + size;
    num_ram_ranges++;
}

static void add_reserved_range(uint64_t addr, uint64_t size)
{
    if (size == 0 || addr + size < addr) {
        return;
    }
    if (num_reserved_ranges >= MAX_RESERVED_RANGES) {
        reserved_ranges_overflow = true;
        return;
    }

    // Reserve whole pages.
    uint64_t start = addr & ~(uint64_t)(PAGE_SIZE - 1);
    uint64_t end   = (addr + size + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);

    // Keep the list sorted by start address.
    int i = num_reserved_ranges;
    while (i > 0 && reserved_ranges[i - 1].start > start) {
        reserved_ranges[i] = reserved_ranges[i - 1];
        i--;
    }
    reserved_ranges[i].start = start;
    reserved_ranges[i].end   = end;
    num_reserved_ranges++;
}

// Returns true if addresses and sizes with the given numbers of cells are
// ones we can read: each must fit in 64 bits.
static bool cells_are_usable(int address_cells, int size_cells)
{
    return address_cells >= 1 && address_cells <= 2 && size_cells >= 1 && size_cells <= 2;
}

// Adds each (address, size) pair in a "reg" style property to the list of
// RAM ranges or reserved ranges.
static void add_ranges(const uint8_t *data, uint32_t data_size, int address_cells, int size_cells, bool reserved)
{
    if (data == NULL || !cells_are_usable(address_cells, size_cells)) {
        return;
    }
    uint32_t entry_size = 4 * (address_cells + size_cells);
    for (uint32_t offset = 0; offset + entry_size <= data_size; offset += entry_size) {
        uint64_t addr = fdt_read_cells(data + offset, address_cells);
        uint64_t size = fdt_read_cells(data + offset + 4 * address_cells, size_cells);
        if (reserved) {
            add_reserved_range(addr, size);
        } else {
            add_ram_range(addr, size);
        }
    }
}

static void add_cpu(const node_info_t *node)
{
    if (node->timebase_hz != 0) {
        fdt_platform.timebase_hz = node->timebase_hz;
    }
    if (node->clock_hz != 0) {
        fdt_platform.cpu_clock_hz = node->clock_hz;
    }
    if (node->d_cache_size != 0) {
        fdt_platform.l1_cache_kb = node->d_cache_size / 1024;
    }

    // Each core has one node, listing the hardware ID of each of its threads.
    int num_threads = node->servers_size / 4;
    if (num_threads > fdt_platform.threads_per_core) {
        fdt_platform.threads_per_core = num_threads;
    }
    uint32_t boot_hw_id = (uint32_t)read_spr(SPR_PIR);
    for (int i = 0; i < num_threads; i++) {
        uint32_t hw_id = fdt_read32(node->servers + 4 * i);
        int index = fdt_platform.num_cpus;
        if (index > MAX_APS) {
            // The list is full. The boot CPU has to be in it, so if this is
            // the boot CPU, it takes the last place.
            fdt_platform.cpus_truncated = true;
            if (hw_id != boot_hw_id) {
                continue;
            }
            index = MAX_APS;
        } else {
            fdt_platform.num_cpus++;
        }
        fdt_platform.cpu_chip_id[index] = node->chip_id;
        fdt_platform.cpu_hw_id[index]   = hw_id;
    }
    if (num_threads > 0 && !node->has_chip_id) {
        fdt_platform.has_chip_ids = false;
    }
}

// Records which chip the memory described by a memory node is attached to.
static void add_memory_regions(const node_info_t *node, int address_cells, int size_cells)
{
    if (node->reg == NULL || !cells_are_usable(address_cells, size_cells)) {
        return;
    }
    uint32_t entry_size = 4 * (address_cells + size_cells);
    for (uint32_t offset = 0; offset + entry_size <= node->reg_size; offset += entry_size) {
        uint64_t addr = fdt_read_cells(node->reg + offset, address_cells);
        uint64_t size = fdt_read_cells(node->reg + offset + 4 * address_cells, size_cells);
        if (size == 0) {
            continue;
        }
        if (!node->has_chip_id || fdt_platform.num_memory_regions == FDT_MAX_MEMORY_REGIONS) {
            fdt_platform.has_chip_ids = false;
            return;
        }
        fdt_memory_region_t *region = &fdt_platform.memory_region[fdt_platform.num_memory_regions++];
        region->start   = addr;
        region->end     = addr + size;
        region->chip_id = node->chip_id;
    }
}

static bool has_prefix(const char *str, const char *prefix)
{
    while (*prefix != '\0') {
        if (*str++ != *prefix++) {
            return false;
        }
    }
    return true;
}

static void add_cache(const node_info_t *node)
{
    // Use the standard cache-level property if we are given it. OPAL
    // firmware doesn't provide it, but names its cache nodes l2-cache@...
    // and l3-cache@... instead.
    uint32_t level = node->cache_level;
    if (level == 0) {
        if (has_prefix(node->name, "l2-cache@")) {
            level = 2;
        } else if (has_prefix(node->name, "l3-cache@")) {
            level = 3;
        }
    }

    // There is one node per core (or core pair). Assume they are all alike.
    int size_kb = node->d_cache_size / 1024;
    if (level == 2 && fdt_platform.l2_cache_kb == 0) {
        fdt_platform.l2_cache_kb = size_kb;
    } else if (level == 3 && fdt_platform.l3_cache_kb == 0) {
        fdt_platform.l3_cache_kb = size_kb;
    }
}

static void copy_cmd_line(const uint8_t *data, uint32_t size)
{
    uint32_t length = 0;
    while (length < size && length < MAX_CMD_LINE_LENGTH - 1 && data[length] != '\0') {
        cmd_line[length] = data[length];
        length++;
    }
    cmd_line[length] = '\0';
}

static void handle_property(const fdt_walk_t *walk, int depth, node_info_t node[], uint64_t *opal_base, uint64_t *opal_entry)
{
    node_info_t *this = &node[depth];
    const char  *name = walk->name;

    // Properties that apply to several kinds of node.
    if (str_equal(name, "device_type")) {
        if (walk->size > 0 && walk->data[walk->size - 1] == '\0') {
            this->device_type = (const char *)walk->data;
        }
    } else if (str_equal(name, "reg")) {
        this->reg      = walk->data;
        this->reg_size = walk->size;
    } else if (str_equal(name, "#address-cells") && walk->size == 4) {
        this->address_cells = fdt_read32(walk->data);
    } else if (str_equal(name, "#size-cells") && walk->size == 4) {
        this->size_cells = fdt_read32(walk->data);
    } else if (str_equal(name, "ibm,chip-id") && walk->size == 4) {
        this->has_chip_id = true;
        this->chip_id     = fdt_read32(walk->data);
    }

    if (depth == DEPTH_ROOT) {
        // The firmware lists the memory it uses in this property. Each entry
        // uses the root node's address and size cells, which may come after
        // it, so it is dealt with at the end of the node.
        if (str_equal(name, "reserved-ranges")) {
            this->reserved      = walk->data;
            this->reserved_size = walk->size;
        }
    } else if (depth == DEPTH_CHILD) {
        if (str_equal(this->name, "chosen")) {
            if (str_equal(name, "bootargs")) {
                copy_cmd_line(walk->data, walk->size);
            }
        } else if (str_equal(this->name, "ibm,opal")) {
            if (str_equal(name, "opal-base-address") && walk->size == 8) {
                *opal_base = fdt_read64(walk->data);
            } else if (str_equal(name, "opal-entry-address") && walk->size == 8) {
                *opal_entry = fdt_read64(walk->data);
            }
        }
    } else if (depth == DEPTH_GRANDCHILD) {
        if (str_equal(name, "ibm,ppc-interrupt-server#s")) {
            this->servers      = walk->data;
            this->servers_size = walk->size;
        } else if (str_equal(name, "timebase-frequency") && walk->size == 4) {
            this->timebase_hz = fdt_read32(walk->data);
        } else if (str_equal(name, "ibm,extended-timebase-frequency") && walk->size == 8) {
            this->timebase_hz = fdt_read64(walk->data);
        } else if (str_equal(name, "clock-frequency") && walk->size == 4) {
            if (this->clock_hz == 0) {
                this->clock_hz = fdt_read32(walk->data);
            }
        } else if (str_equal(name, "ibm,extended-clock-frequency") && walk->size == 8) {
            this->clock_hz = fdt_read64(walk->data);
        } else if (str_equal(name, "d-cache-size") && walk->size == 4) {
            this->d_cache_size = fdt_read32(walk->data);
        } else if (str_equal(name, "cache-level") && walk->size == 4) {
            this->cache_level = fdt_read32(walk->data);
        }
    }
}

static void handle_end_node(int depth, const node_info_t node[])
{
    const node_info_t *this = &node[depth];

    if (depth == DEPTH_ROOT) {
        add_ranges(this->reserved, this->reserved_size, this->address_cells, this->size_cells, true);
    } else if (depth == DEPTH_CHILD) {
        if (str_equal(this->device_type, "memory")) {
            add_ranges(this->reg, this->reg_size, node[DEPTH_ROOT].address_cells, node[DEPTH_ROOT].size_cells, false);
            add_memory_regions(this, node[DEPTH_ROOT].address_cells, node[DEPTH_ROOT].size_cells);
        }
    } else if (depth == DEPTH_GRANDCHILD) {
        const node_info_t *parent = &node[DEPTH_CHILD];
        if (str_equal(parent->name, "reserved-memory")) {
            add_ranges(this->reg, this->reg_size, parent->address_cells, parent->size_cells, true);
        } else if (str_equal(parent->name, "cpus")) {
            if (str_equal(this->device_type, "cpu")) {
                add_cpu(this);
            } else if (str_equal(this->device_type, "cache")) {
                add_cache(this);
            }
        }
    }
}

static void parse_device_tree(const void *fdt, uint64_t *opal_base, uint64_t *opal_entry)
{
    static const node_info_t empty_node = { .address_cells = 2, .size_cells = 1 };

    node_info_t node[MAX_DEPTH + 1];

    fdt_walk_t walk;
    fdt_begin(&walk, fdt);

    int depth = -1;
    while (true) {
        switch (fdt_next(&walk)) {
          case FDT_ITEM_BEGIN_NODE:
            depth++;
            if (depth <= MAX_DEPTH) {
                node[depth] = empty_node;
                node[depth].name = walk.name;
            }
            break;
          case FDT_ITEM_PROPERTY:
            if (depth >= 0 && depth <= MAX_DEPTH) {
                handle_property(&walk, depth, node, opal_base, opal_entry);
            }
            break;
          case FDT_ITEM_END_NODE:
            if (depth >= 0 && depth <= MAX_DEPTH) {
                handle_end_node(depth, node);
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

// Puts the boot CPU first in the CPU list, as the SMP code expects.
static void put_boot_cpu_first(void)
{
    uint32_t boot_hw_id = (uint32_t)read_spr(SPR_PIR);

    for (int i = 0; i < fdt_platform.num_cpus; i++) {
        if (fdt_platform.cpu_hw_id[i] == boot_hw_id) {
            uint32_t boot_chip_id = fdt_platform.cpu_chip_id[i];
            fdt_platform.cpu_hw_id[i]   = fdt_platform.cpu_hw_id[0];
            fdt_platform.cpu_chip_id[i] = fdt_platform.cpu_chip_id[0];
            fdt_platform.cpu_hw_id[0]   = boot_hw_id;
            fdt_platform.cpu_chip_id[0] = boot_chip_id;
            return;
        }
    }

    // The boot CPU isn't listed. We can't trust the list, so only use this CPU.
    fdt_platform.cpu_hw_id[0] = boot_hw_id;
    fdt_platform.num_cpus = 1;
    fdt_platform.has_chip_ids = false;
}

static void add_e820_entry(uint64_t start, uint64_t end)
{
    if (end <= start) {
        return;
    }
    if (boot_params.e820_entries >= E820_MAP_SIZE) {
        fdt_platform.memory_truncated = true;
        return;
    }
    e820_entry_t *entry = &boot_params.e820_map[boot_params.e820_entries++];
    entry->addr = start;
    entry->size = end - start;
    entry->type = E820_RAM;
}

// Builds the memory map: each RAM range, less the reserved ranges within it.
static void build_memory_map(void)
{
    boot_params.e820_entries = 0;

    // If we couldn't record all the reserved ranges, we don't know which
    // memory is safe to write to, so leave the map empty.
    if (reserved_ranges_overflow) {
        return;
    }

    for (int i = 0; i < num_ram_ranges; i++) {
        uint64_t start = ram_ranges[i].start;
        uint64_t end   = ram_ranges[i].end;
        for (int j = 0; j < num_reserved_ranges && start < end; j++) {
            if (reserved_ranges[j].end <= start || reserved_ranges[j].start >= end) {
                continue;
            }
            add_e820_entry(start, reserved_ranges[j].start);
            start = reserved_ranges[j].end;
        }
        add_e820_entry(start, end);
    }
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void fdt_setup(uintptr_t fdt_addr)
{
    const void *fdt = (const void *)fdt_addr;

    uint64_t opal_base  = 0;
    uint64_t opal_entry = 0;

    cmd_line[0] = '\0';
    num_ram_ranges = 0;
    num_reserved_ranges = 0;
    reserved_ranges_overflow = false;

    add_reserved_range(0, LOW_RESERVED_SIZE);

    if (fdt_is_valid(fdt)) {
        uint64_t addr, size;
        for (int i = 0; fdt_reserved_range(fdt, i, &addr, &size); i++) {
            add_reserved_range(addr, size);
        }
        fdt_platform.has_chip_ids = true;
        parse_device_tree(fdt, &opal_base, &opal_entry);
    }

    if (fdt_platform.timebase_hz == 0) {
        fdt_platform.timebase_hz = DEFAULT_TIMEBASE_HZ;
    }
    if (fdt_platform.threads_per_core < 1) {
        fdt_platform.threads_per_core = 1;
    }
    put_boot_cpu_first();

    // There is no screen unless gfx_init() finds one: until then all output
    // goes to the firmware console.
    boot_params.screen_info.orig_video_isVGA = VIDEO_TYPE_NONE;

    build_memory_map();

    opal_init(opal_base, opal_entry);

    pci_scan_device_tree(fdt);
    spd_scan_device_tree(fdt);
    temp_scan_device_tree(fdt);

    // Our exception handlers are little-endian code. All the other CPUs are
    // still held by the firmware, as this call requires. If it fails, an
    // exception will run them as big-endian code, which won't get far.
    if (opal_reinit_cpus(OPAL_REINIT_CPUS_HILE_LE) != OPAL_SUCCESS) {
        fdt_platform.exceptions_unusable = true;
    }

    // Prepare to run with address translation on, with all RAM (including
    // the reserved parts, which hold the firmware and the device tree)
    // identity mapped. The startup code turns it on. A POWER9 has to be
    // put into radix mode by the firmware first. Later CPUs don't, and the
    // firmware does nothing for them, so the result doesn't matter.
    if (mmu_init()) {
        (void)opal_reinit_cpus(OPAL_REINIT_CPUS_MMU_RADIX);
        for (int i = 0; i < num_ram_ranges; i++) {
            mmu_add_ram(ram_ranges[i].start, ram_ranges[i].end);
        }
    }
}

uintptr_t fdt_boot_params(void)
{
    // The command line is also held within the program image, so its address
    // changes whenever the program relocates itself.
    size_t length = 0;
    while (cmd_line[length] != '\0') {
        length++;
    }
    uintptr_t cmd_line_addr = (uintptr_t)cmd_line;
    boot_params.cmd_line_ptr     = (uint32_t)cmd_line_addr;
    boot_params.ext_cmd_line_ptr = (uint32_t)(cmd_line_addr >> 32);
    boot_params.cmd_line_size    = length + 1;

    return (uintptr_t)&boot_params;
}

void fdt_set_frame_buffer(uintptr_t addr, int width, int height, int depth, int stride)
{
    screen_info_t *screen_info = &boot_params.screen_info;

    screen_info->lfb_width      = width;
    screen_info->lfb_height     = height;
    screen_info->lfb_depth      = depth;
    screen_info->lfb_linelength = stride;
    screen_info->lfb_size       = height * stride;
    screen_info->lfb_base       = (uint32_t)addr;
    screen_info->ext_lfb_base   = (uint32_t)((uint64_t)addr >> 32);
    screen_info->capabilities   = LFB_CAPABILITY_64BIT_BASE;
    screen_info->blue_size      = 8;
    screen_info->blue_pos       = 0;
    screen_info->green_size     = 8;
    screen_info->green_pos      = 8;
    screen_info->red_size       = 8;
    screen_info->red_pos        = 16;
    screen_info->rsvd_size      = 8;
    screen_info->rsvd_pos       = 24;

    screen_info->orig_video_isVGA = VIDEO_TYPE_VLFB;
}
