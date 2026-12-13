// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester
//
// Intel MAD address decoder (SKL to NVL), after Linux igen6_edac.c.

#include <stdbool.h>
#include <stdint.h>

#include "memctrl.h"
#include "string.h"

#include "imc.h"

#define ADDR_41_20(v)       ((uint64_t)(v) & 0x3FFFFF00000ULL)
#define HASH_MASK(v)        ((v) & 0xFFFC0)             // Addr[19:6]
#define HASH_LSB_BIT(v)     ((((v) >> 24) & 0x7) + 6)
#define HASH_MODE(v)        (((v) >> 28) & 0x1)

#define MAD_CH_L_MAP(v)     (((v) >> 4) & 0x1)
#define MAD_DIMM_L_MAP(v)   ((v) & 0x1)

#define MC_HASH_ENABLED(v)  ((v) & 0x1)
#define MC_HASH_LSB_BIT(v)  ((((v) >> 1) & 0x7) + 6)

// MEMORY_SLICE_HASH: as CHANNEL_HASH, MC layout in bits 3:0 (2 to 4: two MCs).
#define MS_HASH_TWO_MCS(v)  (((v) & 0xF) >= 2 && ((v) & 0xF) <= 4)

#define TWO_MCS(snap)       ((snap)->layout >= INTEL_MAD_ADL)

// NVL: a DIMM is a byte of MAD_INTRA (density [3:0] x 4 Gb, bit 6 x8, bit 7 two
// ranks) on a 32-bit channel.
#define NVL_DIMM_X8(b)      (((b) >> 6) & 0x1)
#define NVL_DIMM_2R(b)      (((b) >> 7) & 0x1)
#define NVL_DIMM_SIZE(b)    ((uint64_t)(((b) & 0xF) << (NVL_DIMM_X8(b) + NVL_DIMM_2R(b))) << 30)

#define GB_4                (1ULL << 32)

intel_mad_snap_t intel_mad;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// Index of the large DIMM of channel ch (NVL: the larger one, as Linux).
static int dimm_l_map(const intel_mad_snap_t *snap, int mc, int ch)
{
    uint32_t v = snap->mc[mc].mad_intra[ch];
    if (snap->layout == INTEL_MAD_NVL) {
        return NVL_DIMM_SIZE(v & 0xFF) <= NVL_DIMM_SIZE((v >> 8) & 0xFF);
    }
    return MAD_DIMM_L_MAP(v);
}

static uint32_t nvl_dimm(const intel_mad_snap_t *snap, int mc, int ch, bool l)
{
    return (snap->mc[mc].mad_intra[ch] >> ((l == dimm_l_map(snap, mc, ch)) ? 8 : 0)) & 0xFF;
}

// Large (l) or small DIMM of channel ch: size in bytes, device width, ranks.
static uint64_t dimm_size(const intel_mad_snap_t *snap, int mc, int ch, bool l)
{
    uint32_t v = snap->mc[mc].mad_dimm[ch] >> (l ? 0 : 16);
    if (snap->layout == INTEL_MAD_NVL) {
        return NVL_DIMM_SIZE(nvl_dimm(snap, mc, ch, l));
    }
    if (snap->layout == INTEL_MAD_SKL) {
        return (uint64_t)(v & 0x3F) << 30;
    }
    return (uint64_t)(v & 0x7F) << 29;
}

static int dimm_width(const intel_mad_snap_t *snap, int mc, int ch, bool l)
{
    uint32_t v = snap->mc[mc].mad_dimm[ch];
    if (snap->layout == INTEL_MAD_NVL) {
        return NVL_DIMM_X8(nvl_dimm(snap, mc, ch, l)) ? 8 : 16;
    }
    int w = l ? (v >> (snap->layout == INTEL_MAD_SKL ? 8 : 7)) & 0x3 : (v >> 24) & 0x3;
    if (snap->layout == INTEL_MAD_ARL) {
        w &= 0x1;
    }
    return (w < 3) ? 8 << w : 0;
}

static int dimm_ranks(const intel_mad_snap_t *snap, int mc, int ch, bool l)
{
    uint32_t v = snap->mc[mc].mad_dimm[ch];
    if (snap->layout == INTEL_MAD_NVL) {
        return NVL_DIMM_2R(nvl_dimm(snap, mc, ch, l)) + 1;
    }
    if (snap->layout == INTEL_MAD_SKL) {
        return ((v >> (l ? 10 : 26)) & 0x1) + 1;
    }
    return ((v >> (l ? 9 : 26)) & (snap->layout == INTEL_MAD_ARL ? 0x1 : 0x3)) + 1;
}

static uint64_t ch_size(const intel_mad_snap_t *snap, int mc, int ch)
{
    return dimm_size(snap, mc, ch, true) + dimm_size(snap, mc, ch, false);
}

static uint64_t mc_size(const intel_mad_snap_t *snap, int mc)
{
    return ch_size(snap, mc, 0) + ch_size(snap, mc, 1);
}

// Index of the large channel and size of the small one (NVL: by size, as Linux).
static int ch_l_map(const intel_mad_snap_t *snap, int mc)
{
    if (snap->layout == INTEL_MAD_NVL) {
        return ch_size(snap, mc, 0) <= ch_size(snap, mc, 1);
    }
    return MAD_CH_L_MAP(snap->mc[mc].mad_inter);
}

static uint64_t ch_s_size(const intel_mad_snap_t *snap, int mc)
{
    if (snap->layout == INTEL_MAD_NVL) {
        return ch_size(snap, mc, !ch_l_map(snap, mc));
    }
    if (snap->layout == INTEL_MAD_SKL) {
        return (uint64_t)((snap->mc[mc].mad_inter >> 12) & 0x7F) << 30;
    }
    return (uint64_t)((snap->mc[mc].mad_inter >> 12) & 0xFF) << 29;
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

// Splits addr between two slices (MCs, channels, DIMMs): on an address bit or
// a hash including it, below twice the size of the small slice.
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
// ARL, NVL: the mask applies whatever the mode bit.
static int hash_level(const intel_mad_snap_t *snap, uint64_t *addr, uint32_t hash, uint64_t s_size, int l_map)
{
    bool hashed  = (snap->layout >= INTEL_MAD_ARL) || HASH_MODE(hash);
    bool use_reg = (snap->layout != INTEL_MAD_SKL) || hashed;
    return lower_level(addr, hashed ? HASH_MASK(hash) : 0, use_reg ? HASH_LSB_BIT(hash) : 6, s_size, l_map);
}

// Two MCs: interleaved on the MEMORY_SLICE_HASH bit (stacked mode unsupported),
// or on ARL / NVL twins each holding half of every DIMM (MC doesn't change the DIMM).
static bool mc_hash_valid(const intel_mad_snap_t *snap)
{
    uint32_t hash0 = snap->mc[0].mc_hash;
    uint32_t hash1 = snap->mc[1].mc_hash;

    if (mc_size(snap, 0) == 0 || mc_size(snap, 1) == 0) {
        return true;
    }
    // ARL firmware leaves MAD_MC_HASH disabled: only use its bit, as Linux igen6.
    if (snap->layout >= INTEL_MAD_ARL) {
        return memcmp(&snap->mc[0], &snap->mc[1], sizeof(snap->mc[0])) == 0;
    }
    if (!MC_HASH_ENABLED(hash0) || !MC_HASH_ENABLED(hash1) || MC_HASH_LSB_BIT(hash0) != MC_HASH_LSB_BIT(hash1)) {
        return false;
    }
    return MS_HASH_TWO_MCS(snap->ms_hash) && HASH_LSB_BIT(snap->ms_hash) == MC_HASH_LSB_BIT(hash0);
}

static int mc_level(const intel_mad_snap_t *snap, uint64_t *addr)
{
    uint64_t size0 = mc_size(snap, 0);
    uint64_t size1 = mc_size(snap, 1);
    uint64_t mask  = (snap->layout == INTEL_MAD_ADL) ? HASH_MASK(snap->ms_hash) : 0;
    int l_map = (size1 > size0);

    return lower_level(addr, mask, MC_HASH_LSB_BIT(snap->mc[0].mc_hash), l_map ? size0 : size1, l_map);
}

// System -> memory address: the MMIO hole below 4 GB is reclaimed above it.
static bool sys_to_mem(const intel_mad_snap_t *snap, uint64_t pa, uint64_t *addr)
{
    uint64_t tolud = snap->tolud & 0xFFF00000;
    uint64_t tom   = ADDR_41_20(snap->tom);
    uint64_t base  = ADDR_41_20(snap->remap_base);
    uint64_t limit = ADDR_41_20(snap->remap_limit) + (1 << 20);

    if (TWO_MCS(snap)) {
        // As Linux mem_addr_to_sys_addr(): reclaimed at TOM, or at 4 GB if less.
        base  = (tom > GB_4) ? tom : GB_4;
        limit = base + GB_4 - tolud;
    }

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
    int n_mc = TWO_MCS(snap) ? 2 : 1;

    // DDR3 / DDR4 / DDR5 only: no LPDDR, no ECHM (32-bit channel halves, RKL).
    // NVL: no type field in MAD_INTER (the reader checks it).
    for (int mc = 0; mc < n_mc && snap->layout != INTEL_MAD_NVL; mc++) {
        uint32_t type = snap->mc[mc].mad_inter & ((snap->layout == INTEL_MAD_SKL) ? 0x3 : 0xF);
        if (type > 1 || (type == 1 && snap->layout == INTEL_MAD_ICL)) {
            return false;
        }
        // ARL: DDR5 only (type 0 is reserved there).
        if (type != 1 && snap->layout == INTEL_MAD_ARL && mc_size(snap, mc) != 0) {
            return false;
        }
    }
    if (n_mc == 2 && !mc_hash_valid(snap)) {
        return false;
    }

    view->n_mc     = n_mc;
    view->n_ch     = 2;
    view->total_mb = ADDR_41_20(snap->tom) >> 20;
    for (int mc = 0; mc < n_mc; mc++) {
        for (int ch = 0; ch < 2; ch++) {
            int l_map = dimm_l_map(snap, mc, ch);
            for (int l = 0; l < 2; l++) {
                imc_dimm_view_t *dimm = &view->dimm[mc][ch][l ? l_map : !l_map];
                dimm->size_mb   = dimm_size(snap, mc, ch, l) >> 20;
                dimm->ranks     = dimm->size_mb ? dimm_ranks(snap, mc, ch, l) : 0;
                dimm->dev_width = dimm->size_mb ? dimm_width(snap, mc, ch, l) : 0;
            }
        }
    }
    return true;
}

bool intel_mad_decode(const intel_mad_snap_t *snap, uint64_t pa, dram_loc_t *loc)
{
    uint64_t addr;

    if (!snap->valid || !sys_to_mem(snap, pa, &addr)) {
        return false;
    }

    int mc = TWO_MCS(snap) ? mc_level(snap, &addr) : 0;
    const intel_mc_snap_t *regs = &snap->mc[mc];

    int ch = hash_level(snap, &addr, regs->ch_hash, ch_s_size(snap, mc), ch_l_map(snap, mc));
    loc->mc = mc;
    loc->ch = ch;

    // ARL, NVL: undocumented DIMM select with two DIMMs, report the channel.
    if (snap->layout >= INTEL_MAD_ARL && dimm_size(snap, mc, ch, false) != 0) {
        loc->dimm = DRAM_DIMM_ANY;
        return addr < ch_size(snap, mc, ch);
    }

    int l_map = dimm_l_map(snap, mc, ch);
    int dimm = hash_level(snap, &addr, regs->ch_ehash, dimm_size(snap, mc, ch, false), l_map);
    bool l = (dimm == l_map);
    if (addr >= dimm_size(snap, mc, ch, l)) {
        return false;
    }

    loc->dimm = dimm;
    return true;
}
