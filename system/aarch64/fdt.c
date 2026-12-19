// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester.
//
// Minimal read-only Flattened Device Tree parser, for firmware without ACPI.
// Every access is bounds-checked against the sizes in the blob header.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boot.h"
#include "bootparams.h"
#include "efi.h"

#include "string.h"
#include "vmem.h"

#include "fdt.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define FDT_MAGIC           UINT32_C(0xD00DFEED)

#define FDT_BEGIN_NODE      1
#define FDT_END_NODE        2
#define FDT_PROP            3
#define FDT_NOP             4
#define FDT_END             9

#define FDT_HEADER_SIZE     40      // up to and including size_dt_struct (v17)
#define FDT_MIN_VERSION     16      // last_comp_version we understand
#define FDT_MAX_SIZE        (UINT32_C(64) << 20)    // sanity limit

#define FDT_MAX_DEPTH       32

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

typedef struct {
    const uint8_t   *blob;
    uint32_t        total_size;
    uint32_t        struct_off;
    uint32_t        struct_size;
    uint32_t        strings_off;
    uint32_t        strings_size;
} fdt_blob_t;

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static const efi_guid_t EFI_DEVICE_TREE_GUID = {
    0xb1b621d5, 0xf19c, 0x41a5, {0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0}
};

static fdt_blob_t fdt;

//------------------------------------------------------------------------------
// Variables
//------------------------------------------------------------------------------

fdt_t fdt_config = { 0, FDT_PSCI_NONE };

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// Reads a value of 'cells' 32-bit cells (1 or 2), big-endian.
static uint64_t read_cells(const uint8_t *p, int cells)
{
    uint64_t value = 0;
    for (int i = 0; i < cells; i++) {
        value = (value << 32) | fdt_read_be32(p + 4 * i);
    }
    return value;
}

static bool streq(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

// Returns the length of the NUL-terminated string at p, or -1 if it is not
// terminated before limit.
static int bounded_strlen(const uint8_t *p, const uint8_t *limit)
{
    const uint8_t *s = p;
    while (s < limit) {
        if (*s == '\0') {
            return (int)(s - p);
        }
        s++;
    }
    return -1;
}

// True if the property value (a list of NUL-terminated strings) contains str.
static bool prop_has_string(const uint8_t *value, uint32_t len, const char *str)
{
    size_t str_len = strlen(str);
    uint32_t pos = 0;
    while (pos < len) {
        int n = bounded_strlen(value + pos, value + len);
        if (n < 0) {
            return false;
        }
        if ((size_t)n == str_len && memcmp(value + pos, str, str_len) == 0) {
            return true;
        }
        pos += n + 1;
    }
    return false;
}

// True if the property value is exactly the single string str.
static bool prop_is_string(const uint8_t *value, uint32_t len, const char *str)
{
    size_t str_len = strlen(str);
    return len == str_len + 1 && memcmp(value, str, str_len) == 0 && value[str_len] == '\0';
}

// True if a "status" property value says the node is enabled.
static bool status_is_okay(const uint8_t *value, uint32_t len)
{
    return prop_is_string(value, len, "okay") || prop_is_string(value, len, "ok");
}

// Compares a node name against a base name, ignoring any "@unit-address".
static bool node_name_is(const char *name, const char *base)
{
    size_t base_len = strlen(base);
    return strncmp(name, base, base_len) == 0 && (name[base_len] == '\0' || name[base_len] == '@');
}

static uintptr_t find_fdt_in_efi64_system_table(efi64_system_table_t *system_table)
{
    size_t size = system_table->num_config_tables * sizeof(efi64_config_table_t);
    efi64_config_table_t *config_tables = (efi64_config_table_t *)map_region(system_table->config_tables, size, true);
    if (config_tables == NULL) return 0;

    for (uint32_t i = 0; i < system_table->num_config_tables; i++) {
        if (memcmp(&config_tables[i].guid, &EFI_DEVICE_TREE_GUID, sizeof(efi_guid_t)) == 0) {
            return config_tables[i].table;
        }
    }
    return 0;
}

static uintptr_t find_fdt(void)
{
    const boot_params_t *boot_params = (boot_params_t *)boot_params_addr;
    const efi_info_t *efi_info = &boot_params->efi_info;

    if (efi_info->loader_signature == EFI64_LOADER_SIGNATURE) {
        uintptr_t system_table_addr = (uintptr_t)efi_info->sys_tab_hi << 32 | (uintptr_t)efi_info->sys_tab;
        system_table_addr = map_region(system_table_addr, sizeof(efi64_system_table_t), true);
        if (system_table_addr != 0) {
            return find_fdt_in_efi64_system_table((efi64_system_table_t *)system_table_addr);
        }
    }
    return 0;
}

// Maps and validates the FDT header, then maps the whole blob.
static bool open_fdt(uintptr_t addr)
{
    const uint8_t *hdr = (const uint8_t *)map_region(addr, FDT_HEADER_SIZE, true);
    if (hdr == NULL || fdt_read_be32(hdr) != FDT_MAGIC) {
        return false;
    }

    uint32_t total_size    = fdt_read_be32(hdr + 4);
    uint32_t struct_off    = fdt_read_be32(hdr + 8);
    uint32_t strings_off   = fdt_read_be32(hdr + 12);
    uint32_t version       = fdt_read_be32(hdr + 20);
    uint32_t last_comp     = fdt_read_be32(hdr + 24);
    uint32_t strings_size  = fdt_read_be32(hdr + 32);
    uint32_t struct_size   = fdt_read_be32(hdr + 36);

    if (version < FDT_MIN_VERSION || last_comp > 17) {
        return false;
    }
    if (total_size < FDT_HEADER_SIZE || total_size > FDT_MAX_SIZE) {
        return false;
    }
    if (struct_off > total_size || struct_size > total_size - struct_off || (struct_off & 3) != 0) {
        return false;
    }
    if (strings_off > total_size || strings_size > total_size - strings_off) {
        return false;
    }

    const uint8_t *blob = (const uint8_t *)map_region(addr, total_size, true);
    if (blob == NULL) {
        return false;
    }

    fdt.blob         = blob;
    fdt.total_size   = total_size;
    fdt.struct_off   = struct_off;
    fdt.struct_size  = struct_size;
    fdt.strings_off  = strings_off;
    fdt.strings_size = strings_size;
    return true;
}

// Returns the name of the property whose name offset is nameoff, or NULL.
static const char *prop_name(uint32_t nameoff)
{
    if (nameoff >= fdt.strings_size) {
        return NULL;
    }
    const uint8_t *name = fdt.blob + fdt.strings_off + nameoff;
    if (bounded_strlen(name, fdt.blob + fdt.strings_off + fdt.strings_size) < 0) {
        return NULL;
    }
    return (const char *)name;
}

//------------------------------------------------------------------------------
// Structure block walker
//------------------------------------------------------------------------------

// Callbacks for walk_fdt(). Node names exclude the leading path. Properties
// always precede subnodes within a node (FDT specification v0.4 section 5.4).

typedef struct {
    void (*begin_node)(void *ctx, int depth, const char *name);
    void (*property)(void *ctx, int depth, const char *name, const uint8_t *value, uint32_t len);
    void (*end_node)(void *ctx, int depth);
    void *ctx;
} fdt_walker_t;

// Returns true if the whole structure block was walked successfully.
static bool walk_fdt(const fdt_walker_t *walker)
{
    if (fdt.blob == NULL) {
        return false;
    }

    const uint8_t *p   = fdt.blob + fdt.struct_off;
    const uint8_t *end = p + fdt.struct_size;
    int depth = -1;     // the root node is at depth 0

    while (p + 4 <= end) {
        uint32_t token = fdt_read_be32(p);
        p += 4;
        switch (token) {
          case FDT_BEGIN_NODE: {
            int n = bounded_strlen(p, end);
            if (n < 0 || ++depth >= FDT_MAX_DEPTH) {
                return false;
            }
            if (walker->begin_node) {
                walker->begin_node(walker->ctx, depth, (const char *)p);
            }
            p += (n + 1 + 3) & ~3;
            break;
          }
          case FDT_END_NODE:
            if (depth < 0) {
                return false;
            }
            if (walker->end_node) {
                walker->end_node(walker->ctx, depth);
            }
            depth--;
            break;
          case FDT_PROP: {
            if (p + 8 > end || depth < 0) {
                return false;
            }
            uint32_t len     = fdt_read_be32(p);
            uint32_t nameoff = fdt_read_be32(p + 4);
            p += 8;
            if (len > (uint32_t)(end - p)) {
                return false;
            }
            const char *name = prop_name(nameoff);
            if (name == NULL) {
                return false;
            }
            if (walker->property) {
                walker->property(walker->ctx, depth, name, p, len);
            }
            p += (len + 3) & ~UINT32_C(3);
            break;
          }
          case FDT_NOP:
            break;
          case FDT_END:
            return depth == -1;
          default:
            return false;
        }
    }
    return false;
}

//------------------------------------------------------------------------------
// PSCI node
//------------------------------------------------------------------------------

// The PSCI node is usually /psci, but some trees place it under /firmware.
// It is identified by its "arm,psci*" compatible string.

typedef struct {
    bool                is_psci[FDT_MAX_DEPTH];
    fdt_psci_method_t   method[FDT_MAX_DEPTH];
    fdt_psci_method_t   result;
} psci_walk_t;

static void psci_begin_node(void *ctx, int depth, const char *name)
{
    (void)name;
    psci_walk_t *w = (psci_walk_t *)ctx;
    w->is_psci[depth] = false;
    w->method[depth]  = FDT_PSCI_NONE;
}

static void psci_property(void *ctx, int depth, const char *name, const uint8_t *value, uint32_t len)
{
    psci_walk_t *w = (psci_walk_t *)ctx;
    if (streq(name, "compatible")) {
        if (prop_has_string(value, len, "arm,psci")
         || prop_has_string(value, len, "arm,psci-0.2")
         || prop_has_string(value, len, "arm,psci-1.0")) {
            w->is_psci[depth] = true;
        }
    } else if (streq(name, "method")) {
        if (prop_is_string(value, len, "hvc")) {
            w->method[depth] = FDT_PSCI_HVC;
        } else if (prop_is_string(value, len, "smc")) {
            w->method[depth] = FDT_PSCI_SMC;
        }
    } else if (streq(name, "status")) {
        if (!status_is_okay(value, len)) {
            w->method[depth] = FDT_PSCI_NONE;
            w->is_psci[depth] = false;
        }
    }
}

static void psci_end_node(void *ctx, int depth)
{
    psci_walk_t *w = (psci_walk_t *)ctx;
    if (w->is_psci[depth] && w->method[depth] != FDT_PSCI_NONE && w->result == FDT_PSCI_NONE) {
        w->result = w->method[depth];
    }
}

//------------------------------------------------------------------------------
// CPU nodes
//------------------------------------------------------------------------------

typedef struct {
    fdt_cpu_callback_t  fn;
    void                *ctx;
    bool                in_cpus;        // inside /cpus (depth 1)
    int                 address_cells;  // /cpus #address-cells
    bool                in_cpu;         // inside a direct child of /cpus (depth 2)
    bool                is_cpu;         // device_type = "cpu"
    bool                disabled;
    bool                has_reg;
    uint64_t            mpidr;
    fdt_cpu_enable_t    enable_method;
    uint64_t            release_addr;
    int                 count;
} cpu_walk_t;

static void cpu_begin_node(void *ctx, int depth, const char *name)
{
    cpu_walk_t *w = (cpu_walk_t *)ctx;
    if (depth == 1 && streq(name, "cpus")) {
        w->in_cpus = true;
        w->address_cells = 2;   // default value per the DT specification
        return;
    }
    if (w->in_cpus && depth == 2) {
        w->in_cpu        = true;
        // Older trees may omit device_type; accept nodes named cpu@N as well.
        w->is_cpu        = node_name_is(name, "cpu");
        w->disabled      = false;
        w->has_reg       = false;
        w->mpidr         = 0;
        w->enable_method = FDT_CPU_ENABLE_UNKNOWN;
        w->release_addr  = 0;
    }
}

static void cpu_property(void *ctx, int depth, const char *name, const uint8_t *value, uint32_t len)
{
    cpu_walk_t *w = (cpu_walk_t *)ctx;
    if (!w->in_cpus) {
        return;
    }
    if (depth == 1) {
        if (streq(name, "#address-cells") && len == 4) {
            w->address_cells = (int)fdt_read_be32(value);
        }
        return;
    }
    if (!w->in_cpu || depth != 2) {
        return;
    }
    if (streq(name, "device_type")) {
        w->is_cpu = prop_is_string(value, len, "cpu");
    } else if (streq(name, "status")) {
        w->disabled = !status_is_okay(value, len);
    } else if (streq(name, "reg")) {
        // Only the first reg entry identifies the CPU (MPIDR affinity bits).
        if ((w->address_cells == 1 || w->address_cells == 2) && len >= (uint32_t)(4 * w->address_cells)) {
            w->mpidr   = read_cells(value, w->address_cells);
            w->has_reg = true;
        }
    } else if (streq(name, "enable-method")) {
        if (prop_has_string(value, len, "psci")) {
            w->enable_method = FDT_CPU_ENABLE_PSCI;
        } else if (prop_has_string(value, len, "spin-table")) {
            w->enable_method = FDT_CPU_ENABLE_SPIN_TABLE;
        }
    } else if (streq(name, "cpu-release-addr")) {
        // Always 64 bits (two cells), even if #address-cells is 1.
        if (len == 8) {
            w->release_addr = read_cells(value, 2);
        } else if (len == 4) {
            w->release_addr = fdt_read_be32(value);
        }
    }
}

static void cpu_end_node(void *ctx, int depth)
{
    cpu_walk_t *w = (cpu_walk_t *)ctx;
    if (!w->in_cpus) {
        return;
    }
    if (depth == 1) {
        w->in_cpus = false;     // leaving /cpus
        return;
    }
    if (w->in_cpu && depth == 2) {
        w->in_cpu = false;
        if (w->is_cpu && w->has_reg && !w->disabled) {
            if (w->fn) {
                w->fn(w->mpidr, w->enable_method, w->release_addr, w->ctx);
            }
            w->count++;
        }
    }
}

//------------------------------------------------------------------------------
// Device nodes by compatible string
//------------------------------------------------------------------------------

typedef struct {
    const char      *compat;
    uint32_t        phandle;                        // if non-zero, the node must also have this phandle
    int             index;                          // number of matching nodes to skip
    // State of the open node at each depth. Properties precede subnodes, so
    // each node's state is complete when its first subnode (if any) begins.
    int             address_cells[FDT_MAX_DEPTH];   // #address-cells (for its children)
    int             size_cells[FDT_MAX_DEPTH];      // #size-cells (for its children)
    bool            identity[FDT_MAX_DEPTH];        // maps child addresses one-to-one
    bool            match[FDT_MAX_DEPTH];
    bool            disabled[FDT_MAX_DEPTH];
    const uint8_t   *reg[FDT_MAX_DEPTH];
    uint32_t        reg_len[FDT_MAX_DEPTH];
    uint32_t        node_phandle[FDT_MAX_DEPTH];
    int             iommu_cells[FDT_MAX_DEPTH];
    const uint8_t   *iommus[FDT_MAX_DEPTH];
    uint32_t        iommus_len[FDT_MAX_DEPTH];
    bool            found;
    fdt_device_t    result;
} compat_walk_t;

static void compat_begin_node(void *ctx, int depth, const char *name)
{
    (void)name;
    compat_walk_t *w = (compat_walk_t *)ctx;
    w->address_cells[depth] = 2;    // default values per the DT specification
    w->size_cells[depth]    = 1;
    w->identity[depth]      = (depth == 0);
    w->match[depth]         = false;
    w->disabled[depth]      = false;
    w->reg[depth]           = NULL;
    w->reg_len[depth]       = 0;
    w->node_phandle[depth]  = 0;
    w->iommu_cells[depth]   = -1;
    w->iommus[depth]        = NULL;
    w->iommus_len[depth]    = 0;
}

static void compat_property(void *ctx, int depth, const char *name, const uint8_t *value, uint32_t len)
{
    compat_walk_t *w = (compat_walk_t *)ctx;
    if (streq(name, "#address-cells") && len == 4) {
        w->address_cells[depth] = (int)fdt_read_be32(value);
    } else if (streq(name, "#size-cells") && len == 4) {
        w->size_cells[depth] = (int)fdt_read_be32(value);
    } else if (streq(name, "ranges")) {
        w->identity[depth] = (len == 0);
    } else if (streq(name, "compatible")) {
        w->match[depth] = prop_has_string(value, len, w->compat);
    } else if (streq(name, "status")) {
        w->disabled[depth] = !status_is_okay(value, len);
    } else if (streq(name, "reg")) {
        w->reg[depth]     = value;
        w->reg_len[depth] = len;
    } else if (streq(name, "phandle") && len == 4) {
        w->node_phandle[depth] = fdt_read_be32(value);
    } else if (streq(name, "#iommu-cells") && len == 4) {
        w->iommu_cells[depth] = (int)fdt_read_be32(value);
    } else if (streq(name, "iommus")) {
        w->iommus[depth]     = value;
        w->iommus_len[depth] = len;
    }
}

static void compat_end_node(void *ctx, int depth)
{
    compat_walk_t *w = (compat_walk_t *)ctx;
    if (w->found || depth < 1 || !w->match[depth] || w->disabled[depth] || w->reg[depth] == NULL) {
        return;
    }
    if (w->phandle != 0 && w->node_phandle[depth] != w->phandle) {
        return;
    }
    // Every ancestor must map addresses one-to-one, and be enabled itself.
    for (int d = 0; d < depth; d++) {
        if (!w->identity[d] || w->disabled[d]) {
            return;
        }
    }
    int ac = w->address_cells[depth - 1];
    int sc = w->size_cells[depth - 1];
    if (ac < 1 || ac > 2 || sc < 0 || sc > 2 || w->reg_len[depth] < (uint32_t)(4 * (ac + sc))) {
        return;
    }
    if (w->index-- > 0) {
        return;     // a usable match, but not the one asked for
    }
    w->result.addr        = read_cells(w->reg[depth], ac);
    w->result.size        = read_cells(w->reg[depth] + 4 * ac, sc);
    w->result.phandle     = w->node_phandle[depth];
    w->result.iommu_cells = w->iommu_cells[depth];
    w->result.iommus      = w->iommus[depth];
    w->result.iommus_len  = w->iommus_len[depth];
    w->found = true;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void fdt_init(void)
{
    fdt_config.fdt_addr    = 0;
    fdt_config.psci_method = FDT_PSCI_NONE;
    fdt.blob = NULL;

    uintptr_t addr = find_fdt();
    if (addr == 0 || !open_fdt(addr)) {
        return;
    }

    psci_walk_t psci_walk;
    memset(&psci_walk, 0, sizeof(psci_walk));
    fdt_walker_t walker = { psci_begin_node, psci_property, psci_end_node, &psci_walk };
    if (!walk_fdt(&walker)) {
        fdt.blob = NULL;
        return;
    }

    fdt_config.fdt_addr    = addr;
    fdt_config.psci_method = psci_walk.result;
}

static bool find_device(const char *compat, uint32_t phandle, int index, fdt_device_t *dev)
{
    static compat_walk_t compat_walk;
    memset(&compat_walk, 0, sizeof(compat_walk));
    compat_walk.compat  = compat;
    compat_walk.phandle = phandle;
    compat_walk.index   = index;

    fdt_walker_t walker = { compat_begin_node, compat_property, compat_end_node, &compat_walk };
    if (index < 0 || !walk_fdt(&walker) || !compat_walk.found) {
        return false;
    }
    *dev = compat_walk.result;
    return true;
}

bool fdt_find_device(const char *compat, int index, fdt_device_t *dev)
{
    return find_device(compat, 0, index, dev);
}

bool fdt_find_device_by_phandle(const char *compat, uint32_t phandle, fdt_device_t *dev)
{
    return phandle != 0 && find_device(compat, phandle, 0, dev);
}

int fdt_for_each_cpu(fdt_cpu_callback_t fn, void *ctx)
{
    cpu_walk_t cpu_walk;
    memset(&cpu_walk, 0, sizeof(cpu_walk));
    cpu_walk.fn = fn;
    cpu_walk.ctx = ctx;

    fdt_walker_t walker = { cpu_begin_node, cpu_property, cpu_end_node, &cpu_walk };
    if (!walk_fdt(&walker)) {
        return -1;
    }
    return cpu_walk.count;
}
