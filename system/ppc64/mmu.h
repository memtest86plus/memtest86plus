// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_MMU_H
#define PPC64_MMU_H
/**
 * \file
 *
 * Provides the PowerPC (ppc64le) address translation set-up. Where the CPU
 * supports it, we run with the radix MMU enabled and an identity mapping, so
 * that device memory can be mapped with the attributes it needs (which is
 * not possible in real mode). On older CPUs we stay in real mode, which only
 * gives us access to RAM.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Decides whether address translation can be used on this CPU. Called once,
 * on the boot CPU, before any of the functions below.
 */
bool mmu_init(void);

/**
 * Adds an identity mapping for a range of RAM. Called on the boot CPU,
 * before the first call to mmu_start().
 */
void mmu_add_ram(uint64_t start, uint64_t end);

/**
 * Enables address translation on the calling CPU. Called by the startup
 * code on every CPU, in real mode and while holding the startup mutex, on
 * first entry and after each program relocation (as the translation tables
 * are part of the program image). Does nothing if translation can't be used.
 */
void mmu_start(void);

/**
 * Enables address translation again on the calling CPU, using the settings
 * made by the last call to mmu_start(). Called by the exception handler,
 * which is entered in real mode, so that it can write to a display. Does
 * nothing if translation can't be used.
 */
void mmu_resume(void);

/**
 * Returns true if address translation is in use.
 */
bool mmu_is_enabled(void);

/**
 * Adds an identity mapping for a range of device memory, where that range
 * isn't already mapped. Returns false if the range can't be mapped.
 */
bool mmu_map_io(uint64_t start, uint64_t end);

#endif // PPC64_MMU_H
