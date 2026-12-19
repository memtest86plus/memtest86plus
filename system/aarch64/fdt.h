// SPDX-License-Identifier: GPL-2.0
#ifndef _FDT_H_
#define _FDT_H_
/**
 * \file
 *
 * Provides minimal Flattened Device Tree (FDT) support, for UEFI firmware
 * that installs one instead of ACPI tables (e.g. U-Boot on Apple Silicon).
 *
 *//*
 * Copyright (C) 2026 Sam Demeulemeester.
 */

#include <stdbool.h>
#include <stdint.h>

/**
 * PSCI conduit described by the /psci node "method" property.
 */
typedef enum {
    FDT_PSCI_NONE = 0,
    FDT_PSCI_SMC,
    FDT_PSCI_HVC
} fdt_psci_method_t;

/**
 * CPU enable methods described by the /cpus/cpu@N "enable-method" property.
 */
typedef enum {
    FDT_CPU_ENABLE_UNKNOWN = 0,
    FDT_CPU_ENABLE_PSCI,
    FDT_CPU_ENABLE_SPIN_TABLE
} fdt_cpu_enable_t;

/**
 * A struct containing various FDT-related infos for later uses.
 */
typedef struct {
    uintptr_t           fdt_addr;       // 0 if no valid FDT was found
    fdt_psci_method_t   psci_method;
} fdt_t;

/**
 * Global FDT config struct
 */
extern fdt_t fdt_config;

/**
 * Callback invoked by fdt_for_each_cpu() for each enabled CPU node.
 * release_addr is only used for FDT_CPU_ENABLE_SPIN_TABLE (0 if absent).
 */
typedef void (*fdt_cpu_callback_t)(uint64_t mpidr, fdt_cpu_enable_t enable_method,
                                   uint64_t release_addr, void *ctx);

/**
 * Looks for an FDT in the EFI configuration tables, validates it and parses
 * the PSCI node. Does nothing if no FDT is present.
 */
void fdt_init(void);

/**
 * Calls fn for each enabled CPU node under /cpus. Returns the number of
 * nodes reported, or -1 if there is no valid FDT or it is malformed.
 */
int fdt_for_each_cpu(fdt_cpu_callback_t fn, void *ctx);

/**
 * A device node found by fdt_find_device*(). iommus points into the FDT
 * (big-endian cells, NULL if absent); iommu_cells is -1 if absent.
 */
typedef struct {
    uint64_t        addr;           // first reg entry
    uint64_t        size;
    uint32_t        phandle;        // 0 if none
    int             iommu_cells;
    const uint8_t   *iommus;
    uint32_t        iommus_len;     // in bytes
} fdt_device_t;

/**
 * Finds the index'th (from 0) enabled node that lists compat. Its ancestors
 * must all have an empty "ranges", so addr is a CPU physical address.
 */
bool fdt_find_device(const char *compat, int index, fdt_device_t *dev);

/**
 * Finds the usable node with the given phandle, which must also list compat
 * in its compatible property.
 */
bool fdt_find_device_by_phandle(const char *compat, uint32_t phandle, fdt_device_t *dev);

/**
 * Reads a big-endian 32-bit cell, such as one of fdt_device_t's iommus.
 */
static inline uint32_t fdt_read_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

#endif /* _FDT_H_ */
