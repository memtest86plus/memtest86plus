// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) memory mapping.
//
// All of physical memory is directly addressable, so every mapping is the
// identity. Where the CPU supports it we run with address translation on
// (see mmu.h), and all RAM is mapped at startup, so the only mappings we need
// to add here are for device memory. Otherwise we run in hypervisor real
// mode, where there are no mappings to manage.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boot.h"

#include "memsize.h"

#include "mmu.h"

#include "vmem.h"

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

bool paging_incomplete = false;

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

uintptr_t map_region(uintptr_t base_addr, size_t size, bool only_for_startup __attribute__((unused)))
{
    // Reject sizes that would wrap the address space.
    if (base_addr + size < base_addr) {
        return 0;
    }
    // This leaves RAM (which is already mapped) alone.
    if (mmu_is_enabled() && size > 0 && !mmu_map_io(base_addr, base_addr + size)) {
        return 0;
    }
    return base_addr;
}

bool vmem_prepare_execution_contexts(int num_contexts)
{
    return num_contexts >= 1 && num_contexts <= VMEM_MAX_CONTEXTS;
}

bool map_window(int context_id __attribute__((unused)), uintptr_t start_page __attribute__((unused)))
{
    return true;
}

void *first_word_mapping(uintptr_t page, int context_id __attribute__((unused)))
{
    return (void *)(page << PAGE_SHIFT);
}

void *last_word_mapping(uintptr_t page, size_t word_size, int context_id)
{
    return (uint8_t *)first_word_mapping(page, context_id) + (PAGE_SIZE - word_size);
}

uintptr_t page_of(void *addr, int context_id __attribute__((unused)))
{
    return (uintptr_t)addr >> PAGE_SHIFT;
}
