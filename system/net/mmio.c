// SPDX-License-Identifier: GPL-2.0-only

#include "mmio.h"
#include "dma.h"
#include "../memsize.h"
#include "../vmem.h"
#include "../../lib/string.h"

#ifndef NET_HOSTED
#include "boot.h"
#include "../cache.h"
#if defined(__i386__) || defined(__x86_64__)
#include "../cpuid.h"
#include "../msr.h"
#endif
#endif

#if defined(__i386__) || defined(__x86_64__)
#define NET_MMIO_X86 1
#endif

static net_mmio_reason_t mmio_reason;

static void reason_set(net_mmio_reason_t why)
{
    if (mmio_reason == NET_MMIO_OK) {
        mmio_reason = why;
    }
}

void net_mmio_reason_clear(void)
{
    mmio_reason = NET_MMIO_OK;
}

net_mmio_reason_t net_mmio_reason(void)
{
    return mmio_reason;
}

#ifdef NET_MMIO_X86
/* PAT index selects PTE bits: PWT (3), PCD (4) and PAT (7). */
#define PTE_PAT     UINT64_C(0x80)
#define PAT_ENTRIES 8
#define PAT_ENTRY_MASK 0xff
#define PAT_UC 0
#define PAT_PTE_PWT UINT64_C(8)
#define PAT_PTE_PCD UINT64_C(16)
/* The hosted build uses the architectural UC entry (index 3). */
#define PAT_UC_HOSTED (PAT_PTE_PWT | PAT_PTE_PCD)
/* Target BARs and persistent IOMMU unit mappings share the aperture table;
 * each aperture can need up to three 4 KiB split tables (two boundary blocks
 * plus the register block). */
#define MMIO_APERTURES (NET_MAX_TARGETS * NET_PCI_BAR_COUNT + NET_IOMMU_MAX_UNITS)
#define MMIO_TABLES (3 * MMIO_APERTURES)
_Static_assert(MMIO_TABLES >= 3 * MMIO_APERTURES, "split tables cover every aperture");
_Static_assert(MMIO_APERTURES >= NET_MAX_TARGETS * NET_PCI_BAR_COUNT + NET_IOMMU_MAX_UNITS,
               "MMIO apertures cover every target BAR and IOMMU unit");
#define BLOCK_MASK (~(UINT64_C(0x200000) - 1))
#define ADDR_MASK UINT64_C(0x000ffffffffff000)
/* Physical 2 MiB block address bits (bits 51:21), without PDE flags. */
#define PHYS_BLOCK_MASK (ADDR_MASK & BLOCK_MASK)
#define PTE_PRESENT UINT64_C(1)
#define PTE_RW      UINT64_C(2)
#define PTE_KERNEL  (PTE_PRESENT | PTE_RW)

#ifndef NET_HOSTED
_Static_assert(sizeof(pd_tables[0]) / sizeof(pd_tables[0][0]) == 512,
               "page directory table has 512 entries");
_Static_assert(sizeof(pd_tables) == 4 * PAGE_SIZE,
               "four contiguous page directory tables");
#endif

typedef struct {
    uint64_t base, end, first_register, last_register;
} aperture_t;

typedef struct {
    uint64_t block;
    uint64_t physical;
    uintptr_t cpu;
} split_t;

typedef struct {
    unsigned apertures, splits, active_splits;
    uint64_t uc;
    aperture_t aperture[MMIO_APERTURES];
    split_t split[MMIO_TABLES];
    uint8_t active[MMIO_TABLES];
    uint8_t published[MMIO_TABLES];
} mapping_t;
_Static_assert(sizeof(mapping_t) <= PAGE_SIZE, "MMIO metadata fits in one page");

/* Only numeric permanent mappings survive copying the program. */
static net_arena_t metadata;

static mapping_t *mapping(void)
{
    return metadata.cpu ? (mapping_t *)metadata.cpu : NULL;
}

static bool cache_policy(uint64_t *uc)
{
#ifdef NET_HOSTED
    *uc = PAT_UC_HOSTED;
    return true;
#else
    if (!cpuid_info.flags.pae || !cpuid_info.flags.pat || !cpuid_info.flags.msr) {
        return false;
    }
    uint32_t low, high;
    rdmsr(MSR_IA32_PAT, low, high);
    uint64_t pat = ((uint64_t)high << 32) | low;
    /* Use an existing strong UC entry; never mutate firmware's PAT. */
    for (unsigned i = 0; i < PAT_ENTRIES; i++) {
        if (((pat >> (8 * i)) & PAT_ENTRY_MASK) == PAT_UC) {
            *uc = ((i & 1) ? PAT_PTE_PWT : 0) |
                  ((i & 2) ? PAT_PTE_PCD : 0) |
                  ((i & 4) ? PTE_PAT : 0);
            return true;
        }
    }
    return false;
#endif
}

/* True when [start, start + size) ends at or before limit; subtraction keeps
 * the check safe when start + size would wrap. */
static bool range_ends_within(uint64_t start, uint64_t size, uint64_t limit)
{
    return start <= limit && limit - start >= size;
}

/* True when [start, start + size) ends past limit, or starts after it. */
static bool range_ends_past(uint64_t start, uint64_t size, uint64_t limit)
{
    return start > limit || limit - start < size;
}

static bool next_block(uint64_t block, uint64_t last, uint64_t *next)
{
    if (block >= last || last - block <= VM_PAGE_SIZE) {
        return false;
    }
    *next = block + VM_PAGE_SIZE;
    return true;
}

static uint64_t pte_for(mapping_t *m, uint64_t page)
{
    uint64_t entry = page | PTE_KERNEL;
    for (unsigned i = 0; i < m->apertures; i++) {
        aperture_t *a = &m->aperture[i];
        if (page >= a->end || range_ends_within(page, PAGE_SIZE, a->base)) {
            continue;
        }
        /* Register pages retain compatible UC aliases; other BAR pages are absent. */
        entry = page;
        if (page < a->last_register && range_ends_past(page, PAGE_SIZE, a->first_register)) {
            entry |= PTE_KERNEL | m->uc;
        }
    }
    return entry;
}

/* Mirrors the per-page presence policy evaluated by pte_for(). */
static bool page_present(const mapping_t *m, uint64_t page)
{
    bool present = true;
    for (unsigned i = 0; i < m->apertures; i++) {
        const aperture_t *a = &m->aperture[i];
        if (page >= a->end || range_ends_within(page, PAGE_SIZE, a->base)) {
            continue;
        }
        present = page < a->last_register &&
                  range_ends_past(page, PAGE_SIZE, a->first_register);
    }
    return present;
}

static bool partial_block(mapping_t *m, uint64_t block)
{
    for (unsigned i = 0; i < m->apertures; i++) {
        aperture_t *a = &m->aperture[i];
        if (block >= a->end || range_ends_within(block, VM_PAGE_SIZE, a->base)) {
            continue;
        }
        if (block < a->base || range_ends_past(block, VM_PAGE_SIZE, a->end) ||
            (block < a->last_register && range_ends_past(block, VM_PAGE_SIZE, a->first_register))) {
            return true;
        }
    }
    return false;
}

static bool split_present(const mapping_t *m, uint64_t block)
{
    for (unsigned i = 0; i < m->splits; i++) {
        if (m->active[i] && m->split[i].block == block) {
            return true;
        }
    }
    return false;
}

static bool reserve_split(mapping_t *m, uint64_t block)
{
    if (split_present(m, block)) {
        return true;
    }
    split_t *s = NULL;
    unsigned slot = 0;
    for (unsigned i = 0; i < m->splits; i++) {
        if (!m->active[i]) {
            s = &m->split[i];
            slot = i;
            break;
        }
    }
    if (!s) {
        if (m->splits == MMIO_TABLES || m->active_splits == MMIO_TABLES) {
            reason_set(NET_MMIO_SPLIT);
            return false;
        }
        s = &m->split[m->splits];
        net_arena_t arena;
        if (!net_arena_create(&arena, PAGE_SIZE, PAGE_SIZE)) {
            reason_set(NET_MMIO_ARENA);
            return false;
        }
        s->physical = arena.physical;
        s->cpu = arena.cpu;
        slot = m->splits;
        m->splits++;
    }
    s->block = block;
    m->published[slot] = 0;
    m->active[slot] = 1;
    m->active_splits++;
    return true;
}
#endif /* NET_MMIO_X86 */

uint64_t net_mmio_pde(uint64_t physical, uint64_t fallback)
{
#ifdef NET_MMIO_X86
    mapping_t *m = mapping();
    if (!m) {
        return fallback;
    }
    /* Strip to physical-block bits only; see net_mmio_base(). */
    uint64_t block = physical & PHYS_BLOCK_MASK;
    for (unsigned i = 0; i < m->splits; i++) {
        if (m->active[i] && m->split[i].block == block) {
            /* Keep a present fallback while a reserved table is still being
             * built so map_region() installs an entry net_reconnect() can
             * subsequently replace with the published split table. */
            return m->published[i] ? (m->split[i].physical | PTE_KERNEL) : fallback;
        }
    }
    for (unsigned i = 0; i < m->apertures; i++) {
        aperture_t *a = &m->aperture[i];
        if (block >= a->base && range_ends_within(block, VM_PAGE_SIZE, a->end)) {
            return 0;
        }
    }
    return fallback;
#else
    (void)physical;
    return fallback;
#endif
}

bool net_mmio_range_present(uint64_t physical, size_t size)
{
#ifdef NET_MMIO_X86
    if (!size) {
        return true;
    }
    if (size - 1 > UINT64_MAX - physical) {
        return false;
    }
    mapping_t *m = mapping();
    if (!m) {
        return true;
    }
    uint64_t last = physical + size - 1;
    uint64_t page = physical & ~((uint64_t)PAGE_SIZE - 1);
    for (;;) {
        uint64_t block = page & BLOCK_MASK;
        bool intersects = false;
        for (unsigned i = 0; i < m->apertures; i++) {
            const aperture_t *a = &m->aperture[i];
            if (block < a->end && !range_ends_within(block, VM_PAGE_SIZE, a->base)) {
                intersects = true;
                break;
            }
        }
        if (!intersects) {
            uint64_t block_end = block + (VM_PAGE_SIZE - 1);
            if (last <= block_end) {
                break;
            }
            page = block_end + 1;
            continue;
        }
        if (!page_present(m, page)) {
            return false;
        }
        if (last - page < PAGE_SIZE) {
            break;
        }
        page += PAGE_SIZE;
    }
    return true;
#else
    (void)physical;
    (void)size;
    return true;
#endif
}

uint64_t net_mmio_base(uint64_t entry)
{
#ifdef NET_MMIO_X86
    if ((entry & (PTE_PRESENT | PTE_PAT)) == (PTE_PRESENT | PTE_PAT)) {
        /* The mask keeps only physical block address bits 51:21. All PDE flag
         * and attribute bits are deliberately stripped: present/RW/PS/PAT for
         * leaf mappings, and present/RW/US/PWT/PCD/PAT/NX/software bits for
         * non-leaf or vendor-defined entries. Keeping low bits such as present
         * or the leaf PS/PAT positions would make the returned block depend on
         * entry type, break map_region() physical-block matching, and risk
         * copying 2 MiB leaf PS/PAT positions into a split-table pointer.
         * Callers needing permissions or cache attributes must apply them at
         * the 4 KiB PTE level, not infer them from this physical block value. */
        return entry & PHYS_BLOCK_MASK;
    }
    mapping_t *m = mapping();
    if (m && (entry & PTE_PRESENT)) {
        for (unsigned i = 0; i < m->splits; i++) {
            if (m->active[i] && m->published[i] &&
                (entry & ADDR_MASK) == m->split[i].physical) {
                return m->split[i].block;
            }
        }
    }
    return UINT64_MAX;
#else
    (void)entry;
    return UINT64_MAX;
#endif
}

void net_reconnect(void)
{
#ifdef NET_MMIO_X86
    mapping_t *m = mapping();
    if (!m) {
        return;
    }
#ifndef NET_HOSTED
    /* This is called before AP start or after all CPUs rendezvous for movement. */
    __asm__ volatile("wbinvd" ::: "memory");
    for (unsigned dir = 0; dir < 4; dir++) {
        for (unsigned i = 0; i < 512; i++) {
            uint64_t base = net_mmio_base(pd_tables[dir][i]);
            if (base != UINT64_MAX) {
                pd_tables[dir][i] = net_mmio_pde(base, pd_tables[dir][i]);
            }
        }
    }
    uintptr_t root = (uintptr_t)(cpuid_info.flags.lm ? pml4 : pdp);
    __asm__ volatile("mov %0, %%cr3" : : "r"(root) : "memory");
#endif
#endif /* NET_MMIO_X86 */
}

uintptr_t net_mmio_map(const net_bar_t *bar, uint32_t offset, uint32_t size)
{
    if (!size || offset > bar->size || size > bar->size - offset || bar->base > UINTPTR_MAX ||
        bar->size > UINTPTR_MAX - bar->base) {
        reason_set(NET_MMIO_RANGE);
        return 0;
    }
#ifdef NET_MMIO_X86
    uint64_t uc;
    if (!cache_policy(&uc)) {
        reason_set(NET_MMIO_PAT);
        return 0;
    }
    if (!metadata.cpu && !net_arena_create(&metadata, sizeof(mapping_t), PAGE_SIZE)) {
        reason_set(NET_MMIO_ARENA);
        return 0;
    }
    mapping_t *m = mapping();
    m->uc = uc;
    uint64_t first = bar->base + offset;
    /* first + size is an exclusive bound used by the split loop below;
     * keep it from wrapping on targets where uintptr_t is narrow. */
    if (size - 1 > UINTPTR_MAX - first) {
        reason_set(NET_MMIO_RANGE);
        return 0;
    }
    uint64_t last = first + size;
    for (unsigned i = 0; i < m->apertures; i++) {
        aperture_t *a = &m->aperture[i];
        if (bar->base < a->end && a->base < bar->base + bar->size) {
            reason_set(NET_MMIO_OVERLAP);
            return 0;
        }
    }
    if (m->apertures == MMIO_APERTURES) {
        reason_set(NET_MMIO_APERTURE);
        return 0;
    }
    unsigned old_count = m->apertures, old_active = m->active_splits;
    m->aperture[m->apertures++] = (aperture_t){bar->base, bar->base + bar->size, first, last};
    /* Only boundary blocks and blocks containing register pages need 4 KiB tables.
     * Count them before reserving any: a capacity failure must leave no
     * unpublished tables active. */
    uint64_t first_block = bar->base & BLOCK_MASK;
    uint64_t last_block = (bar->base + bar->size - 1) & BLOCK_MASK;
    uint64_t range_first = first & BLOCK_MASK;
    bool first_in_range = first_block >= range_first && first_block < last;
    bool last_in_range = last_block >= range_first && last_block < last;
    unsigned needed = 0;
    if (partial_block(m, first_block) && !split_present(m, first_block) && !first_in_range) {
        needed++;
    }
    if (last_block != first_block && partial_block(m, last_block) && !split_present(m, last_block) && !last_in_range) {
        needed++;
    }
    unsigned available = MMIO_TABLES - m->active_splits;
    if (needed > available) {
        reason_set(NET_MMIO_SPLIT);
        goto fail;
    }
    for (uint64_t block = range_first; block < last;) {
        if (!split_present(m, block)) {
            if (needed >= available) {
                reason_set(NET_MMIO_SPLIT);
                goto fail;
            }
            needed++;
        }
        uint64_t next;
        if (!next_block(block, last, &next)) {
            break;
        }
        block = next;
    }
    if (partial_block(m, first_block) && !first_in_range && !split_present(m, first_block) && !reserve_split(m, first_block)) {
        goto fail;
    }
    if (last_block != first_block && partial_block(m, last_block) && !last_in_range && !split_present(m, last_block) && !reserve_split(m, last_block)) {
        goto fail;
    }
    for (uint64_t block = range_first; block < last;) {
        if (!split_present(m, block) && !reserve_split(m, block)) {
            goto fail;
        }
        uint64_t next;
        if (!next_block(block, last, &next)) {
            break;
        }
        block = next;
    }
    uintptr_t cpu = map_region(first, size, false);
    if (!cpu) {
        reason_set(NET_MMIO_MAP);
        goto fail;
    }
    for (unsigned i = 0; i < m->splits; i++) {
        if (!m->active[i]) {
            continue;
        }
        uint64_t *pt = (uint64_t *)m->split[i].cpu;
        for (unsigned page = 0; page < 512; page++) {
            pt[page] = pte_for(m, m->split[i].block + page * PAGE_SIZE);
        }
        /* Only now may the table redirect an arbitrary page in its block. */
        m->published[i] = 1;
    }
    net_dma_publish();
    net_reconnect();
    return cpu;
fail:
    m->apertures = old_count;
    for (unsigned i = 0; i < m->splits; i++) {
        if (m->active[i] && !m->published[i]) {
            m->active[i] = 0;
        }
    }
    m->active_splits = old_active;
    /* Every pre-existing active split is published; rollback only finds the unpublished active entries created by this attempt. */
    return 0;
#else
    uintptr_t cpu = map_region(bar->base + offset, size, false);
    if (!cpu) {
        reason_set(NET_MMIO_MAP);
    }
    return cpu;
#endif
}

#ifdef NET_HOSTED
void net_mmio_reset(void)
{
#ifdef NET_MMIO_X86
    metadata = (net_arena_t){0};
#endif
    net_mmio_reason_clear();
}
#endif
