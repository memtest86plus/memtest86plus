// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_FDTSETUP_H
#define PPC64_FDTSETUP_H
/**
 * \file
 *
 * Provides the platform set-up for OpenPOWER machines, which describe their
 * hardware with a flattened device tree rather than with UEFI and ACPI tables.
 * This takes the place of the EFI set-up code used on other architectures.
 */

#include <stdbool.h>
#include <stdint.h>

#include "boot.h"

/**
 * The maximum number of memory regions we record the location of.
 */
#define FDT_MAX_MEMORY_REGIONS  64

/**
 * A region of RAM, and the chip (NUMA node) it is attached to.
 */
typedef struct {
    uint64_t    start;
    uint64_t    end;
    uint32_t    chip_id;
} fdt_memory_region_t;

/**
 * Platform information collected from the device tree by fdt_setup().
 */
typedef struct {
    uint64_t    timebase_hz;                // frequency of the timebase register
    uint64_t    cpu_clock_hz;               // CPU clock frequency (0 if unknown)
    int         num_cpus;                   // number of CPU threads found
    int         threads_per_core;
    uint32_t    cpu_hw_id[MAX_APS + 1];     // hardware ID of each thread, boot CPU first
    int         l1_cache_kb;                // cache sizes (0 if unknown)
    int         l2_cache_kb;
    int         l3_cache_kb;
    bool        has_chip_ids;               // the chip of every CPU and memory region is known
    uint32_t    cpu_chip_id[MAX_APS + 1];   // chip of each thread, in the same order as cpu_hw_id
    int         num_memory_regions;
    fdt_memory_region_t memory_region[FDT_MAX_MEMORY_REGIONS];
    bool        memory_truncated;           // there was more memory than we could record
    bool        cpus_truncated;             // there were more CPU threads than we could record
    bool        exceptions_unusable;        // the firmware wouldn't have exceptions taken in little-endian mode
} fdt_platform_t;

extern fdt_platform_t fdt_platform;

/**
 * Collects the platform information from the device tree at fdt_addr, builds
 * the boot parameters from it, and initialises the firmware interface. Called
 * once by the startup code, on the boot CPU, before any other C code except
 * reloc().
 */
void fdt_setup(uintptr_t fdt_addr);

/**
 * Returns the address of the boot parameters. They are held within the
 * program image, so the startup code calls this again each time the program
 * has relocated itself.
 */
uintptr_t fdt_boot_params(void);

/**
 * Records a frame buffer in the boot parameters, for the screen code to use
 * as the display. It has the given size in pixels and line length in bytes.
 * depth must be 32, with blue in the least significant byte of each pixel.
 */
void fdt_set_frame_buffer(uintptr_t addr, int width, int height, int depth, int stride);

#endif // PPC64_FDTSETUP_H
