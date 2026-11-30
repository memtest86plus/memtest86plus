// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester
//
// Intel MAD address decoder (SKL to RKL), after Linux igen6_edac.c.

#include <stdbool.h>
#include <stdint.h>

#include "memctrl.h"

#include "imc.h"

#define ADDR_41_20(v)       ((uint64_t)(v) & 0x3FFFFF00000ULL)
#define HASH_MASK(v)        ((v) & 0xFFFC0)             // Addr[19:6]
#define HASH_LSB_BIT(v)     ((((v) >> 24) & 0x7) + 6)
#define HASH_MODE(v)        (((v) >> 28) & 0x1)

#define MAD_CH_L_MAP(v)     (((v) >> 4) & 0x1)
#define MAD_DIMM_L_MAP(v)   ((v) & 0x1)

#define GB_4                (1ULL << 32)

intel_mad_snap_t intel_mad;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static uint64_t ch_s_size(const intel_mad_snap_t *snap)
{
    if (snap->layout == INTEL_MAD_SKL) {
        return (uint64_t)((snap->mc.mad_inter >> 12) & 0x7F) << 30;
    }
    return (uint64_t)((snap->mc.mad_inter >> 12) & 0xFF) << 29;
}

// Large (l) or small DIMM of channel ch: size in bytes, device width, ranks.
static uint64_t dimm_size(const intel_mad_snap_t *snap, int ch, bool l)
{
    uint32_t v = snap->mc.mad_dimm[ch] >> (l ? 0 : 16);
    if (snap->layout == INTEL_MAD_SKL) {
        return (uint64_t)(v & 0x3F) << 30;
    }
    return (uint64_t)(v & 0x7F) << 29;
}

static int dimm_width(const intel_mad_snap_t *snap, int ch, bool l)
{
    uint32_t v = snap->mc.mad_dimm[ch];
    int w = l ? (v >> (snap->layout == INTEL_MAD_SKL ? 8 : 7)) & 0x3 : (v >> 24) & 0x3;
    return (w < 3) ? 8 << w : 0;
}

static int dimm_ranks(const intel_mad_snap_t *snap, int ch, bool l)
{
    uint32_t v = snap->mc.mad_dimm[ch];
    if (snap->layout == INTEL_MAD_SKL) {
        return ((v >> (l ? 10 : 26)) & 0x1) + 1;
    }
    return ((v >> (l ? 9 : 26)) & 0x3) + 1;
}

static int parity(uint64_t v)
{
    int p = 0;
    while (v != 0) {
        p ^= 1;
        v &= v - 1;
    }
    return p;
}

// Splits addr between two slices (channels, or DIMMs of a channel): on an address
// bit or a hash including it, below twice the size of the small slice.
static int lower_level(uint64_t *addr, uint64_t hash_mask, int bit, uint64_t s_size, int l_map)
{
    if (*addr >= 2 * s_size) {
        *addr -= s_size;
        return l_map;
    }

    int id = hash_mask ? parity(*addr & (hash_mask | (1ULL << bit))) : (int)((*addr >> bit) & 1);
    *addr = (*addr >> (bit + 1)) << bit | (*addr & ((1ULL << bit) - 1));
    return id;
}

// SKL hash registers are undocumented: used in hash mode only, else Addr[6].
static int hash_level(const intel_mad_snap_t *snap, uint64_t *addr, uint32_t hash, uint64_t s_size, int l_map)
{
    bool hashed  = HASH_MODE(hash);
    bool use_reg = (snap->layout != INTEL_MAD_SKL) || hashed;
    return lower_level(addr, hashed ? HASH_MASK(hash) : 0, use_reg ? HASH_LSB_BIT(hash) : 6, s_size, l_map);
}

// System -> memory address: the MMIO hole below 4 GB is reclaimed above it.
static bool sys_to_mem(const intel_mad_snap_t *snap, uint64_t pa, uint64_t *addr)
{
    uint64_t tolud = snap->tolud & 0xFFF00000;
    uint64_t tom   = ADDR_41_20(snap->tom);
    uint64_t base  = ADDR_41_20(snap->remap_base);
    uint64_t limit = ADDR_41_20(snap->remap_limit) + (1 << 20);

    if (pa < tolud) {
        *addr = pa;
    } else if (pa < GB_4 || pa >= ADDR_41_20(snap->touud)) {
        return false;
    } else if (base < limit && pa >= base && pa < limit) {
        *addr = pa - base + tolud;
    } else {
        *addr = pa;
    }
    return *addr < tom;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

bool intel_mad_view(const intel_mad_snap_t *snap, imc_view_t *view)
{
    // DDR3 / DDR4 only: no LPDDR, no ECHM (32-bit channel halves, RKL).
    uint32_t type = snap->mc.mad_inter & ((snap->layout == INTEL_MAD_SKL) ? 0x3 : 0xF);
    if (type > 1 || (type == 1 && snap->layout == INTEL_MAD_ICL)) {
        return false;
    }

    view->n_mc     = 1;
    view->n_ch     = 2;
    view->total_mb = ADDR_41_20(snap->tom) >> 20;
    for (int ch = 0; ch < 2; ch++) {
        int l_map = MAD_DIMM_L_MAP(snap->mc.mad_intra[ch]);
        for (int l = 0; l < 2; l++) {
            imc_dimm_view_t *dimm = &view->dimm[0][ch][l ? l_map : !l_map];
            dimm->size_mb   = dimm_size(snap, ch, l) >> 20;
            dimm->ranks     = dimm->size_mb ? dimm_ranks(snap, ch, l) : 0;
            dimm->dev_width = dimm->size_mb ? dimm_width(snap, ch, l) : 0;
        }
    }
    return true;
}

bool intel_mad_decode(const intel_mad_snap_t *snap, uint64_t pa, dram_loc_t *loc)
{
    const intel_mc_snap_t *regs = &snap->mc;
    uint64_t addr;

    if (!snap->valid || !sys_to_mem(snap, pa, &addr)) {
        return false;
    }

    int ch = hash_level(snap, &addr, regs->ch_hash, ch_s_size(snap), MAD_CH_L_MAP(regs->mad_inter));
    int l_map = MAD_DIMM_L_MAP(regs->mad_intra[ch]);
    int dimm = hash_level(snap, &addr, regs->ch_ehash, dimm_size(snap, ch, false), l_map);
    bool l = (dimm == l_map);
    if (addr >= dimm_size(snap, ch, l)) {
        return false;
    }

    loc->mc   = 0;
    loc->ch   = ch;
    loc->dimm = dimm;
    return true;
}
