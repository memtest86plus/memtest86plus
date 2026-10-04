// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "mmio.h"
#include "dma.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
static unsigned allocations;
static void *allocated[80];
static net_arena_t arenas[80];
static bool fail_map;
static uint64_t map_pde;
bool net_arena_create_impl(net_arena_t *a, size_t size, size_t align)
{
    size = (size + 4095) & ~(size_t)4095;
    assert(allocations < 80);
    void *p = aligned_alloc(align, size);
    assert(p);
    memset(p, 0, size);
    *a = (net_arena_t){.physical = 0x100000 + allocations * 65536, .cpu = (uintptr_t)p, .size = size};
    allocated[allocations] = p;
    arenas[allocations++] = *a;
    return true;
}
uintptr_t map_region(uintptr_t p, size_t size, bool startup)
{
    (void)size;
    (void)startup;
    if (fail_map) {
        return 0;
    }
    /* Mirror the x86 map_region() 2 MiB PDE insertion made before the new
     * split table is published. */
    uint64_t block = p & ~(UINT64_C(0x200000) - 1);
    map_pde = net_mmio_pde(block, block | 0x83);
    return p;
}
int main(void)
{
    net_bar_t bar = {.base = 0x80401000, .size = 0x10000};
    assert(net_mmio_map(&bar, 0, 0x4000) == bar.base);
    assert(allocations == 2); /* One metadata arena and one split page table. */
    uint64_t pde = net_mmio_pde(0x80400000, 0x80400083);
    assert(pde == (arenas[1].physical | 3));
    assert(net_mmio_base(UINT64_C(0x8000000080400083)) == 0x80400000);
    assert(net_mmio_pde(UINT64_C(0x8000000080400000), 0x80400083) == pde);
    assert(net_mmio_base(pde) == 0x80400000);
    assert(net_mmio_range_present(0x80401000, 0x4000));
    assert(!net_mmio_range_present(0x80405000, PAGE_SIZE));
    assert(!net_mmio_range_present(0x80404000, 0x2000));
    assert(net_mmio_range_present(0x80400000, PAGE_SIZE));
    uint64_t *pt = (uint64_t *)arenas[1].cpu;
    assert(pt[0] == 0x80400003); /* Adjacent RAM remains WB and present. */
    assert(pt[1] == 0x8040101b); /* Strong UC register page. */
    assert(!(pt[5] & 1));        /* Other decoded device pages are inaccessible. */
    assert(pt[17] == 0x80411003);
    assert(net_mmio_pde(0x80600000, 0x80600083) == 0x80600083);
    assert(!net_mmio_map(&bar, 0, 0x4000)); /* Reject overlapping controller ownership. */
    net_bar_t large = {.base = 0x90000000, .size = 0x800000};
    assert(net_mmio_map(&large, 0, 4096) == large.base);
    /* A BAR covering a whole 2 MiB block must still get a present alias PDE
     * before its split table is published. */
    assert(map_pde == (UINT64_C(0x90000083)));
    assert(net_mmio_range_present(0x90000000, 4096));
    assert(!net_mmio_range_present(0x90001000, PAGE_SIZE));
    assert(!net_mmio_range_present(0x90200000, PAGE_SIZE));
    assert(allocations == 3);
    assert(!net_mmio_pde(0x90200000, 0x90200083));
    assert(net_mmio_pde(0x90000000, 0x90000083) == (arenas[2].physical | 3));
    /* A failed mapping rolls its unpublished table back but keeps the arena
     * for reuse; a retry reuses the same table without allocating another. */
    net_bar_t failing = {.base = 0x80a01000, .size = 0x10000};
    fail_map = true;
    assert(!net_mmio_map(&failing, 0, 0x4000));
    assert(allocations == 4);
    assert(net_mmio_pde(0x80a00000, 0x80a00083) == 0x80a00083);
    assert(net_mmio_base(arenas[3].physical | 3) == UINT64_MAX);
    fail_map = false;
    assert(net_mmio_map(&failing, 0, 0x4000) == failing.base);
    assert(allocations == 4);
    assert(net_mmio_pde(0x80a00000, 0x80a00083) == (arenas[3].physical | 3));
    assert(net_mmio_base(arenas[3].physical | 3) == 0x80a00000);
    /* A failed distinct block allocates one slot; a second distinct failure
     * and the later retry reuse that unpublished arena instead of leaking. */
    net_bar_t failing2 = {.base = 0x80c01000, .size = 0x10000};
    net_bar_t failing3 = {.base = 0x80e01000, .size = 0x10000};
    fail_map = true;
    assert(!net_mmio_map(&failing2, 0, 0x4000));
    assert(allocations == 5);
    assert(!net_mmio_map(&failing3, 0, 0x4000));
    assert(allocations == 5);
    fail_map = false;
    assert(net_mmio_map(&failing2, 0, 0x4000) == failing2.base);
    assert(allocations == 5);
    assert(net_mmio_pde(0x80c00000, 0x80c00083) == (arenas[4].physical | 3));
    assert(net_mmio_base(arenas[4].physical | 3) == 0x80c00000);
    for (unsigned i = 0; i < 100; i++) {
        assert(net_mmio_pde(0x80400000, 0x80400083) == pde);
        net_reconnect();
    }
    assert(allocations == 5);
    /* The split table is finite; a window needing more than 96 tables fails
     * before reserving any of them. */
    net_mmio_reason_clear();
    net_bar_t huge = {.base = 0xB0000000, .size = 97 * 0x200000};
    assert(!net_mmio_map(&huge, 0, huge.size));
    assert(net_mmio_reason() == NET_MMIO_SPLIT);
    assert(allocations == 5);
    /* A mapping in the final 2 MiB block must terminate without wrapping. */
    net_bar_t top = {.base = UINTPTR_MAX & ~(UINT64_C(0x1FFFFF)), .size = PAGE_SIZE};
    assert(net_mmio_map(&top, 0, PAGE_SIZE) == top.base);
    /* X540-class BAR: exactly 2 MiB, with only the register prefix requested. */
    net_bar_t two_meg = {.base = 0xA0000000, .size = 0x200000};
    assert(net_mmio_map(&two_meg, 0, 0x20000) == two_meg.base);
    assert(map_pde == (UINT64_C(0xA0000083)));
    assert(net_mmio_pde(0xA0000000, 0xA0000083) == (arenas[allocations - 1].physical | 3));
    assert(net_mmio_range_present(0xA0000000, 0x20000));
    assert(!net_mmio_range_present(0xA0020000, PAGE_SIZE));

    for (unsigned i = 0; i < allocations; i++) {
        free(allocated[i]);
    }
    net_mmio_reset();
    puts("MMIO: minimal page tables, compatible aliases, neighbouring RAM and repeated window rebuilding passed");
}
