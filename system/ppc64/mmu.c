// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) address translation set-up. See mmu.h.
//
// We use the radix MMU introduced by POWER9 (ISA 3.0), in the same way as a
// Linux host kernel: the partition table entry for partition 0 points to a
// process table, whose entry for process 0 points to the root of a radix
// tree. All our addresses are in the lowest quadrant of the address space,
// so are translated using that tree.
//
// The tree covers a 52-bit address space with two levels: a root table of
// 8192 entries, each covering 512GB and pointing to a second level table of
// 512 entries, each of which maps a 1GB page. All the tables are held within
// the program image, and their entries are big-endian.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "registers.h"

#include "mmu.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define ADDRESS_BITS            52

#define ROOT_INDEX_BITS         13
#define ROOT_ENTRIES            (1 << ROOT_INDEX_BITS)
#define ROOT_SHIFT              39

#define LEAF_INDEX_BITS         9
#define LEAF_ENTRIES            (1 << LEAF_INDEX_BITS)
#define LEAF_SHIFT              30

// The number of second level tables, so the number of different 512GB
// regions of the address space that we can have mappings in.

#define MAX_LEAF_TABLES         32

// The partition and process tables both have a 16 byte entry size. We only
// use the first entry in each, but follow Linux in making the partition
// table 64KB. The architecture's size fields are log2(size) - 12.

#define TABLE_SIZE_SHIFT        16
#define TABLE_SIZE              (1 << TABLE_SIZE_SHIFT)
#define TABLE_SIZE_FIELD        (TABLE_SIZE_SHIFT - 12)

// The radix tree size field for a 52-bit address space, as it appears in
// partition and process table entries.

#define RADIX_TREE_SIZE         (((uint64_t)0x2 << 61) | ((uint64_t)0x5 << 5))

#define PATB_HOST_RADIX         ((uint64_t)1 << 63)
#define PATB_GUEST_RADIX        ((uint64_t)1 << 63)

// Radix tree entry bits.

#define RTE_VALID               ((uint64_t)1 << 63)
#define RTE_LEAF                ((uint64_t)1 << 62)
#define RTE_REFERENCED          0x100
#define RTE_CHANGED             0x080
#define RTE_NON_IDEMPOTENT      0x020   // device memory: not cached, guarded
#define RTE_PRIVILEGED          0x008
#define RTE_READ                0x004
#define RTE_WRITE               0x002
#define RTE_EXECUTE             0x001

#define RTE_RAM_ATTRS           (RTE_PRIVILEGED | RTE_READ | RTE_WRITE | RTE_EXECUTE)
#define RTE_IO_ATTRS            (RTE_PRIVILEGED | RTE_READ | RTE_WRITE | RTE_NON_IDEMPOTENT)

// The number of TLB sets to flush when using the radix MMU on POWER9.

#define TLB_SETS                128

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static uint64_t partition_table[TABLE_SIZE / 8] __attribute__((aligned(TABLE_SIZE)));
static uint64_t process_table[TABLE_SIZE / 8]   __attribute__((aligned(TABLE_SIZE)));

static uint64_t root_table[ROOT_ENTRIES] __attribute__((aligned(ROOT_ENTRIES * 8)));

static uint64_t leaf_tables[MAX_LEAF_TABLES][LEAF_ENTRIES] __attribute__((aligned(LEAF_ENTRIES * 8)));

static uint16_t leaf_table_root_index[MAX_LEAF_TABLES];

static int num_leaf_tables = 0;

// The address the root table had when the pointers in the tables were last
// set. This is copied with the tables when the program relocates itself, so
// no longer matches when the pointers need to be set again.

static uintptr_t tables_linked_at = 0;

static bool mmu_usable = false;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static inline uint64_t to_be64(uint64_t value)
{
    return __builtin_bswap64(value);
}

static void link_leaf_table(int i)
{
    root_table[leaf_table_root_index[i]] = to_be64(RTE_VALID | (uintptr_t)leaf_tables[i] | LEAF_INDEX_BITS);
}

static void link_tables(void)
{
    for (int i = 0; i < num_leaf_tables; i++) {
        link_leaf_table(i);
    }

    process_table[0] = to_be64(RADIX_TREE_SIZE | (uintptr_t)root_table | ROOT_INDEX_BITS);
    process_table[1] = 0;

    partition_table[0] = to_be64(PATB_HOST_RADIX  | RADIX_TREE_SIZE | (uintptr_t)root_table | ROOT_INDEX_BITS);
    partition_table[1] = to_be64(PATB_GUEST_RADIX | (uintptr_t)process_table | TABLE_SIZE_FIELD);

    tables_linked_at = (uintptr_t)root_table;
}

static uint64_t *find_leaf_table(int root_index)
{
    for (int i = 0; i < num_leaf_tables; i++) {
        if (leaf_table_root_index[i] == root_index) {
            return leaf_tables[i];
        }
    }
    if (num_leaf_tables == MAX_LEAF_TABLES) {
        return NULL;
    }
    int i = num_leaf_tables++;
    leaf_table_root_index[i] = root_index;
    link_leaf_table(i);
    return leaf_tables[i];
}

// Maps each 1GB page that overlaps the given range and isn't already mapped.
static bool map_range(uint64_t start, uint64_t end, uint64_t attrs)
{
    if (end <= start || end > ((uint64_t)1 << ADDRESS_BITS)) {
        return false;
    }
    uint64_t first_page = start >> LEAF_SHIFT;
    uint64_t last_page  = (end - 1) >> LEAF_SHIFT;
    for (uint64_t page = first_page; page <= last_page; page++) {
        uint64_t *leaf_table = find_leaf_table(page >> LEAF_INDEX_BITS);
        if (leaf_table == NULL) {
            return false;
        }
        uint64_t *entry = &leaf_table[page & (LEAF_ENTRIES - 1)];
        if (*entry == 0) {
            // Set the referenced and changed bits now, so the CPU never
            // needs to update the entry.
            *entry = to_be64(RTE_VALID | RTE_LEAF | (page << LEAF_SHIFT) | RTE_REFERENCED | RTE_CHANGED | attrs);
        }
    }
    __asm__ __volatile__ ("ptesync" : : : "memory");
    return true;
}

// Invalidates every translation cached by the calling CPU, which may be
// left over from whatever ran before us or from before we relocated. This
// follows the sequence used by Linux.

#define TLBIEL(rb, ric, prs)                                \
    __asm__ __volatile__ (                                  \
        ".machine push\n"                                   \
        ".machine power9\n"                                 \
        "tlbiel %0, %1, " #ric ", " #prs ", 1\n"            \
        ".machine pop"                                      \
        : /* no outputs */                                  \
        : "b" ((uint64_t)(rb)), "b" ((uint64_t)0)           \
        : "memory"                                          \
    )

#define TLBIEL_RB(set)      (((uint64_t)(set) << 12) | ((uint64_t)3 << 10))

static void flush_translations(void)
{
    __asm__ __volatile__ ("ptesync" : : : "memory");

    // First the partition scoped translations (flushing all the caches
    // along with the first set of the TLB), then the process scoped ones.
    TLBIEL(TLBIEL_RB(0), 2, 0);
    for (int set = 1; set < TLB_SETS; set++) {
        TLBIEL(TLBIEL_RB(set), 0, 0);
    }
    TLBIEL(TLBIEL_RB(0), 2, 1);
    for (int set = 1; set < TLB_SETS; set++) {
        TLBIEL(TLBIEL_RB(set), 0, 1);
    }

    __asm__ __volatile__ (
        "ptesync\n"
        ".machine push\n"
        ".machine power9\n"
        "slbia 7\n"
        ".machine pop\n"
        "isync"
        : : : "memory"
    );
}

// Turns on translation. We are identity mapped, so just carry on.
static void enable_translation(void)
{
    uint64_t msr;
    __asm__ __volatile__ ("mfmsr %0" : "=r" (msr));
    msr |= MSR_IR | MSR_DR;
    __asm__ __volatile__ ("mtmsrd %0\n" "isync" : : "r" (msr) : "memory");
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

bool mmu_init(void)
{
    switch (PVR_VERSION(read_spr(SPR_PVR))) {
      case PVR_POWER9:
      case PVR_POWER9P:
      case PVR_POWER10:
      case PVR_POWER11:
        mmu_usable = true;
        break;
      default:
        mmu_usable = false;
        break;
    }
    // The tables must be aligned to their size. That is always so after
    // the program has relocated itself, but depends on the boot loader when
    // first loaded.
    if ((uintptr_t)root_table % sizeof(root_table) != 0) {
        mmu_usable = false;
    }
    return mmu_usable;
}

void mmu_add_ram(uint64_t start, uint64_t end)
{
    // If we can't map all of the RAM, we have to stay in real mode.
    if (mmu_usable && !map_range(start, end, RTE_RAM_ATTRS)) {
        mmu_usable = false;
    }
}

void mmu_start(void)
{
    if (!mmu_usable) {
        return;
    }

    if (tables_linked_at != (uintptr_t)root_table) {
        link_tables();
        __asm__ __volatile__ ("ptesync" : : : "memory");
    }

    // Select the radix MMU, using process tables, and point the CPU at our
    // tables. We are partition 0, process 0.
    //
    // Whatever ran before us may also have asked for exceptions to be taken
    // with translation on, at a high address. Our vectors are the real mode
    // ones, so ask for those again.
    uint64_t lpcr = read_spr(SPR_LPCR);
    lpcr &= ~(uint64_t)LPCR_AIL;
    switch (PVR_VERSION(read_spr(SPR_PVR))) {
      case PVR_POWER10:
      case PVR_POWER11:
        lpcr &= ~(uint64_t)LPCR_HAIL;
        break;
      default:
        break;
    }
    write_spr(lpcr | LPCR_UPRT | LPCR_HR, SPR_LPCR);
    __asm__ __volatile__ ("isync");
    write_spr((uintptr_t)partition_table | TABLE_SIZE_FIELD, SPR_PTCR);
    write_spr(0, SPR_LPIDR);
    write_spr(0, SPR_PIDR);

    // Whatever ran before us may have been using the storage keys.
    write_spr(0, SPR_AMR);
    write_spr(0, SPR_IAMR);
    __asm__ __volatile__ ("isync");

    flush_translations();

    enable_translation();
}

void mmu_resume(void)
{
    // If the program has been moved but mmu_start() hasn't been called
    // since, the CPU is still using the tables in the old copy of the
    // program, which may have been overwritten.
    if (mmu_usable && tables_linked_at == (uintptr_t)root_table) {
        enable_translation();
    }
}

bool mmu_is_enabled(void)
{
    return mmu_usable;
}

bool mmu_map_io(uint64_t start, uint64_t end)
{
    return mmu_usable && map_range(start, end, RTE_IO_ATTRS);
}
