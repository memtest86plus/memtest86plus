// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2004-2026 Sam Demeulemeester
//
// ------------------------
//
// Platform-specific code for IMC configuration, ECC support, etc.
//

#include <stdbool.h>

#include "config.h"
#include "cpuinfo.h"
#include "smbios.h"
#include "spd.h"

#include "string.h"

#include "memctrl.h"
#include "imc/imc.h"

#include "display.h"

imc_info_t imc = {"UNDEF", 0, 0, 0, 0, 0, 0, 0, 0};

ecc_info_t ecc_status = {false, ECC_ERR_NONE, 0, 0, 0, 0};

imc_view_t imc_view;

typedef enum {
    DECODE_UNSUPPORTED,
    DECODE_BAD_MAP,
    DECODE_BAD_TOPOLOGY,
    DECODE_DISABLED,
    DECODE_NO_SPD,
    DECODE_SPD_MISMATCH,
    DECODE_SIZE_MISMATCH,
    DECODE_OK
} decode_state_t;

// SPD slot (SMBus address - 0x50) of a DIMM position, for two channels of two DIMMs.
#define LAYOUT_CH_MAJOR     0x0     // 2 x channel + DIMM: Intel, AMD AM5
#define LAYOUT_CH_SWAP      0x1     // MC channel 0 is board channel B
#define LAYOUT_DIMM_MAJOR   0x2     // 2 x DIMM + channel: AMD AM4
#define LAYOUT_MC_CHANNEL   0x4     // two MCs: an MC per board channel
#define LAYOUT_MC_HALF      0x8     // two MCs: each holds half of every DIMM

typedef uint8_t slot_layout_t;

static decode_state_t decode_state;

static slot_layout_t slot_layout;

// SPD slot of each DIMM position, filled by the cross-check.
static uint8_t slot_map[IMC_VIEW_MAX_MC][IMC_VIEW_MAX_CH][IMC_VIEW_MAX_DIMM];

// ----------------------
// -- Private functions --
// ----------------------

static uint8_t topology_slot(slot_layout_t layout, uint8_t mc, uint8_t ch, uint8_t dimm)
{
    uint8_t chan = mc * imc_view.n_ch + ch;
    uint8_t n_chan = imc_view.n_mc * imc_view.n_ch;

    if (layout & (LAYOUT_MC_CHANNEL | LAYOUT_MC_HALF)) {
        chan = (layout & LAYOUT_MC_CHANNEL) ? mc : ch;
        n_chan = 2;
    }
    if (layout & LAYOUT_CH_SWAP) {
        chan ^= 1;
    }
    if (layout & LAYOUT_DIMM_MAJOR) {
        return dimm * n_chan + chan;
    }
    return chan * IMC_VIEW_MAX_DIMM + dimm;
}

// The IMC geometry must match the SPD of each slot, with no SPD left over.
// any_dimm: a lone DIMM may sit in either position (1 DIMM per channel).
static decode_state_t check_view(slot_layout_t layout, bool any_dimm)
{
    uint32_t slot_size[MAX_SPD_SLOT] = { 0 };
    uint64_t total_mb = 0;

    for (uint8_t mc = 0; mc < imc_view.n_mc; mc++) {
        for (uint8_t ch = 0; ch < imc_view.n_ch; ch++) {
            const imc_dimm_view_t *views = imc_view.dimm[mc][ch];
            for (uint8_t dimm = 0; dimm < IMC_VIEW_MAX_DIMM; dimm++) {
                const imc_dimm_view_t *view = &views[dimm];
                if (view->size_mb == 0) {
                    continue;
                }
                uint8_t slot = topology_slot(layout, mc, ch, dimm);
                if (any_dimm && views[dimm ^ 1].size_mb == 0
                    && (slot >= MAX_SPD_SLOT || !spd_slot_cache[slot].isValid)) {
                    slot = topology_slot(layout, mc, ch, dimm ^ 1);
                }
                if (slot >= MAX_SPD_SLOT || !spd_slot_cache[slot].isValid
                    || (view->ranks != 0 && view->ranks != spd_slot_cache[slot].ranks)
                    || (view->dev_width != 0 && view->dev_width != spd_slot_cache[slot].dev_width)) {
                    return DECODE_SPD_MISMATCH;
                }
                slot_map[mc][ch][dimm] = slot;
                slot_size[slot] += view->size_mb;
                total_mb += view->size_mb;
            }
        }
    }
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        uint32_t spd_size = spd_slot_cache[slot].isValid ? spd_slot_cache[slot].module_size : 0;
        if (slot_size[slot] != spd_size) {
            return DECODE_SPD_MISMATCH;
        }
    }
    if (imc_view.total_mb != 0 && total_mb != imc_view.total_mb) {
        return DECODE_SIZE_MISMATCH;
    }
    return DECODE_OK;
}

#ifdef DIMM_DIAG
static int diag_try = -1;                       // layout attempt that was kept
static slot_layout_t diag_default_layout;
#endif

static decode_state_t decode_check(void)
{
    const spd_info *ref = NULL;
    bool amd = (amd_df.status != AMD_DF_NO_SNAPSHOT);

    if (!enable_dimm_decode) {
        return DECODE_DISABLED;
    }
    if (amd_df.status == AMD_DF_BAD_REVISION) {
        return DECODE_BAD_MAP;
    }
    if (amd_df.status == AMD_DF_BAD_TOPOLOGY) {
        return DECODE_BAD_TOPOLOGY;
    }
    if (imc_view.n_mc == 0 || imc_view.n_mc > IMC_VIEW_MAX_MC || imc_view.n_ch > IMC_VIEW_MAX_CH) {
        return DECODE_UNSUPPORTED;
    }

    for (int slot = 0; ref == NULL && slot < MAX_SPD_SLOT; slot++) {
        if (spd_slot_cache[slot].isValid) {
            ref = &spd_slot_cache[slot];
        }
    }
    if (ref == NULL || ref->dev_width == 0) {
        return DECODE_NO_SPD;
    }

    if (!amd && imc_view.n_mc == 1) {
        return check_view(slot_layout, false);
    }

    // Platform layout first, then swapped channels, then the other AMD/Intel rule.
    // Then again with any_dimm: boards with one DIMM per channel vary.
    slot_layout_t other = amd ? LAYOUT_DIMM_MAJOR : LAYOUT_MC_CHANNEL | LAYOUT_MC_HALF;
    if (!amd && intel_mad.layout >= INTEL_MAD_ARL) {
        other = 0;
    }
    for (int try = 0; try < 8; try++) {
        slot_layout_t layout = slot_layout ^ (try & 0x1) ^ ((try & 0x2) ? other : 0);
        decode_state_t state = check_view(layout, try >= 4);
        if (state != DECODE_SPD_MISMATCH) {
            slot_layout = layout;
#ifdef DIMM_DIAG
            diag_try = try;
#endif
            return state;
        }
    }
    return DECODE_SPD_MISMATCH;
}

// ---------------------
// -- Public function --
// ---------------------

void memctrl_init(void)
{
    ecc_status.ecc_enabled = false;

    if (!enable_mch_read) {
        return;
    }

    switch(imc.family) {
      case IMC_K8:
      case IMC_K10:
      case IMC_K11:
      case IMC_K12:
      case IMC_K14:
      case IMC_K15:
      case IMC_K16:
        get_imc_config_amd_prezen();
        break;
      case IMC_K17:
      case IMC_K19_VRM:
      case IMC_K19_CZN:
      case IMC_K19_RPL:
      case IMC_K19_RBT:
      case IMC_K19_PHX:
      case IMC_K1A_GRG:
      case IMC_K1A_KRN:
        get_imc_config_amd_zen();
        break;
      case IMC_NHM:
      case IMC_NHM_E:
      case IMC_WMR_E:
        get_imc_config_intel_nhm();
        break;
      case IMC_WMR:
        get_imc_config_intel_wmr();
        break;
      case IMC_SNB:
      case IMC_IVB:
        get_imc_config_intel_snb();
        break;
      case IMC_HSW:
        get_imc_config_intel_hsw();
        break;
      case IMC_SKL:
      case IMC_KBL:
        get_imc_config_intel_skl();
        break;
      case IMC_SNB_E:
      case IMC_IVB_E:
      case IMC_HSW_E:
      case IMC_BDW_E:
      case IMC_BDW_DE:
        get_imc_config_intel_ep();
        break;
      case IMC_RKL:
        get_imc_config_intel_icl();
        break;
      case IMC_RPL:
      case IMC_ADL:
        get_imc_config_intel_adl();
        break;
      case IMC_ARL:
      case IMC_MTL:
      case IMC_LNL:
      case IMC_PTL:
        get_imc_config_intel_mtl();
        break;
      case IMC_NVL_S:
        get_imc_config_intel_nvl();
        break;
      default:
        break;
    }

    // Consistency check
    if (imc.tCL == 0 || imc.tRCD == 0 || imc.tRP == 0 || imc.tRAS == 0) {
        imc.freq = 0;
    }
}

void memctrl_poll_ecc(void)
{
    if (!ecc_status.ecc_enabled) {
        return;
    }

    switch(imc.family) {
      case IMC_K17:
      case IMC_K19_VRM:
      case IMC_K19_CZN:
      case IMC_K19_RPL:
      case IMC_K19_RBT:
      case IMC_K19_PHX:
      case IMC_K1A_GRG:
      case IMC_K1A_KRN:
        poll_ecc_amd_zen(true);
        break;
      default:
        break;
    }
}

void memctrl_decode_init(void)
{
    uint8_t slot_order[MAX_SPD_SLOT];

    // AM4: SPD addresses go by DIMM first (A1 0x50, B1 0x51, A2 0x52, B2 0x53).
    slot_layout = (amd_df.client && !amd_df.ddr5) ? LAYOUT_DIMM_MAJOR : LAYOUT_CH_MAJOR;
    if (amd_df.umc0_b) {
        slot_layout |= LAYOUT_CH_SWAP;
    }
    // Two Intel MCs: an MC per board channel on ADL / RPL, halves of DIMMs on ARL / NVL.
    // ARL: MC channel 0 is the A sockets, at the second pair of SPD addresses.
    if (intel_mad.valid && intel_mad.layout >= INTEL_MAD_ADL) {
        slot_layout = (intel_mad.layout == INTEL_MAD_ADL) ? LAYOUT_MC_CHANNEL : LAYOUT_MC_HALF;
        if (intel_mad.layout == INTEL_MAD_ARL) {
            slot_layout |= LAYOUT_CH_SWAP;
        }
    }

#ifdef DIMM_DIAG
    diag_default_layout = slot_layout;
#endif
    decode_state = decode_check();

    // Firmware lists sockets by channel, then DIMM: give the SPD slots that way.
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        slot_order[slot] = slot;
    }
    if (slot_layout & LAYOUT_DIMM_MAJOR) {
        slot_order[1] = 2;
        slot_order[2] = 1;
    }
    // ARL: channel A, listed first unless B is, has the second SPD address pair.
    if (imc.family == IMC_ARL && strstr(dmi_slot_info[0].locator, "ChannelB") == NULL) {
        slot_order[0] = 2;
        slot_order[1] = 3;
        slot_order[2] = 0;
        slot_order[3] = 1;
    }
    smbios_map_spd_slots(slot_order);
}

bool memctrl_decode_addr(uint64_t pa, dram_loc_t *loc)
{
    if (decode_state != DECODE_OK) {
        return false;
    }
    if (amd_df.status == AMD_DF_OK ? !amd_df_decode(&amd_df, pa, loc) : !intel_mad_decode(&intel_mad, pa, loc)) {
        return false;
    }
    if (loc->dimm == DRAM_DIMM_ANY) {
        loc->slot      = slot_map[loc->mc][loc->ch][0];
        loc->slot_mask = 1 << loc->slot | 1 << slot_map[loc->mc][loc->ch][1];
    } else {
        loc->slot      = slot_map[loc->mc][loc->ch][loc->dimm];
        loc->slot_mask = 1 << loc->slot;
    }
    return true;
}

bool memctrl_decode_on(void)
{
    return decode_state == DECODE_OK;
}

const char *memctrl_decode_status(void)
{
    switch (decode_state) {
      case DECODE_BAD_MAP:
        return "unsupported address map";
      case DECODE_BAD_TOPOLOGY:
        return "unsupported topology";
      case DECODE_DISABLED:
        return "disabled";
      case DECODE_NO_SPD:
        return "no SPD data";
      case DECODE_SPD_MISMATCH:
        return "IMC/SPD mismatch";
      case DECODE_SIZE_MISMATCH:
        return "size mismatch";
      case DECODE_OK:
        return "on";
      default:
        return "unsupported platform";
    }
}

#ifdef DIMM_DIAG
// -----------------------------------------------------------------------------
// Diagnostics pages 1 (status, slots) and 2 (registers)
// -----------------------------------------------------------------------------

static const char *layout_name(slot_layout_t layout)
{
    static const char * const name[] = {
        "0x50+2*ch+DIMM, UMC0=A", "0x50+2*ch+DIMM, UMC0=B", "0x50+2*DIMM+ch, UMC0=A", "0x50+2*DIMM+ch, UMC0=B"
    };
    // Intel with two MCs: a pair of SPD addresses (a board channel) is an MC, or a channel of both MCs.
    static const char * const name_mc[] = {
        "SPD 50-51/52-53 = MC0/MC1", "SPD 50-51/52-53 = MC1/MC0", "SPD 50-51/52-53 = ch0/ch1 of both MCs",
        "SPD 50-51/52-53 = ch1/ch0 of both MCs"
    };
    if (layout & (LAYOUT_MC_CHANNEL | LAYOUT_MC_HALF)) {
        return name_mc[((layout & LAYOUT_MC_HALF) ? 2 : 0) | (layout & LAYOUT_CH_SWAP)];
    }
    return name[layout & 0x3];
}

static int put64(int row, int col, uint64_t value)
{
    col = printf(row, col, "%08x", (uintptr_t)(uint32_t)(value >> 32));
    return printf(row, col, "%08x", (uintptr_t)(uint32_t)value);
}

static void put_str(int row, int col, const char *str, int max)
{
    while (*str && max-- > 0) {
        printc(row, col++, *str++);
    }
}

static void diag_status_page(int row)
{
    static const char * const df_rev[] = { "DF2", "DF3", "DF3.5", "DF4", "DF4.2" };
    static const char * const df_status[] = { "no snapshot", "bad revision", "bad topology", "ok" };
    bool amd = (amd_df.status != AMD_DF_NO_SNAPSHOT || amd_df.client);

    printf(row++, 0, "Decoder: %s", memctrl_decode_status());
    if (amd) {
        printf(row++, 0, "Path: AMD %s, snapshot %s, D18F0x40=%08x, client=%i ddr5=%i",
               (amd_df.status == AMD_DF_OK) ? df_rev[amd_df.rev] : "-", df_status[amd_df.status],
               (uintptr_t)amd_df.rev_reg, (int)amd_df.client, (int)amd_df.ddr5);
    } else if (intel_mad.valid || intel_mad.tom != 0) {
        static const char * const mad_layout[] = { "SKL-CML", "RKL", "ADL-RPL (two MCs)",
                                                   "ARL-S (two MCs, a DIMM half each)",
                                                   "NVL-S (two MCs, a DIMM half each)" };
        printf(row++, 0, "Path: Intel MAD, %s layout%s", mad_layout[intel_mad.layout],
               intel_mad.valid ? "" : ", snapshot REFUSED (type or MC hash)");
    } else {
        prints(row++, 0, "Path: none (no decoder snapshot for this platform)");
    }
    printf(row++, 0, "CPUID family %x ext.family %x model %x ext.model %x, imc.family %x",
           (uintptr_t)cpuid_info.version.family, (uintptr_t)cpuid_info.version.extendedFamily,
           (uintptr_t)cpuid_info.version.model, (uintptr_t)cpuid_info.version.extendedModel, (uintptr_t)imc.family);
    printf(row++, 0, "SPD layout: %s", layout_name(slot_layout));
    printf(row++, 0, "   default: %s", layout_name(diag_default_layout));

    bool two_mc = (intel_mad.valid && imc_view.n_mc == 2);
    if ((amd_df.status == AMD_DF_OK || two_mc) && enable_dimm_decode) {
        // Re-runs the attempts, then the one in use (it fills the slot map). d = default, x = other channel
        // order, r = other address rule (AMD), o = other use of the two MCs (Intel), +a = any DIMM position.
        static const char * const try_name[2][4] = { { "d", "x", "r", "rx" }, { "d", "x", "o", "ox" } };
        slot_layout_t other = two_mc ? LAYOUT_MC_CHANNEL | LAYOUT_MC_HALF : LAYOUT_DIMM_MAJOR;
        int col = prints(row, 0, "Layout fit:");
        for (int try = 0; try < 8; try++) {
            // ARL, NVL: the other use of the two MCs is not tried (the MC is not decoded there).
            if (two_mc && intel_mad.layout >= INTEL_MAD_ARL && (try & 0x2)) {
                continue;
            }
            decode_state_t state = check_view(diag_default_layout ^ (try & 0x1) ^ ((try & 0x2) ? other : 0), try >= 4);
            col = printf(row, col, " %s%s=%s%s", try_name[two_mc][try & 0x3], (try >= 4) ? "+a" : "",
                         (state == DECODE_OK) ? "ok" : (state == DECODE_SIZE_MISMATCH) ? "sz" : "no",
                         (try == diag_try) ? "*" : "");
        }
        row++;
        if (diag_try >= 0) {
            check_view(slot_layout, diag_try >= 4);
        }
    }
    printf(row++, 0, "IMC view: %i MC x %i ch, map total %u MB", (int)imc_view.n_mc, (int)imc_view.n_ch,
           (uintptr_t)imc_view.total_mb);
    row++;

    prints(row++, 0, "slot addr size MB rk  w serial   MC ch DIMM IMC MB socket (SMBIOS)    DMI serial");
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        const spd_info *spdi = &spd_slot_cache[slot];
        if (!spdi->isValid) {
            continue;
        }
        printf(row, 0, "%i    0x%x %7u %2u %2u %08x", slot, (uintptr_t)(0x50 + slot), (uintptr_t)spdi->module_size,
               (uintptr_t)spdi->ranks, (uintptr_t)spdi->dev_width, (uintptr_t)spdi->serial);
        // A module held by two controller positions (halves): the first one, the total size, then '+'.
        uint32_t slot_mb = 0;
        for (int mc = 0; mc < imc_view.n_mc && mc < IMC_VIEW_MAX_MC; mc++) {
            for (int ch = 0; ch < imc_view.n_ch && ch < IMC_VIEW_MAX_CH; ch++) {
                for (int dimm = 0; dimm < IMC_VIEW_MAX_DIMM; dimm++) {
                    if (decode_state == DECODE_OK && imc_view.dimm[mc][ch][dimm].size_mb != 0
                        && slot_map[mc][ch][dimm] == slot) {
                        if (slot_mb == 0) {
                            printf(row, 34, "%i  %i  %i", mc, ch, dimm);
                        } else {
                            printc(row, 50, '+');
                        }
                        slot_mb += imc_view.dimm[mc][ch][dimm].size_mb;
                        printf(row, 44, "%6u", (uintptr_t)slot_mb);
                    }
                }
            }
        }
        int dmi = smbios_spd_slot_dmi(slot);
        if (dmi >= 0) {
            put_str(row, 51, dmi_slot_info[dmi].locator, 17);
            put_str(row, 69, dmi_slot_info[dmi].serial, 11);
        } else {
            prints(row, 51, "(no SMBIOS match)");
        }
        row++;
    }
    row++;
    printf(row++, 0, "SMBIOS sockets: %i (label matched by serial when 'serial' = 'DMI serial')", dmi_num_slots);
    for (int mc = 0; mc < imc_view.n_mc && mc < IMC_VIEW_MAX_MC; mc++) {
        for (int ch = 0; ch < imc_view.n_ch && ch < IMC_VIEW_MAX_CH && row < SCREEN_HEIGHT - 1; ch++) {
            const imc_dimm_view_t *v = imc_view.dimm[mc][ch];
            if (imc_view.n_mc > 1) {
                printf(row, 0, "MC%i", mc);
            } else {
                prints(row, 0, "IMC");
            }
            printf(row++, 4, "ch%i: DIMM0 %u MB %ur x%u, DIMM1 %u MB %ur x%u", ch,
                   (uintptr_t)v[0].size_mb, (uintptr_t)v[0].ranks, (uintptr_t)v[0].dev_width,
                   (uintptr_t)v[1].size_mb, (uintptr_t)v[1].ranks, (uintptr_t)v[1].dev_width);
        }
    }
}

static void diag_register_page(int row)
{
    if (amd_df.status != AMD_DF_NO_SNAPSHOT) {
        bool four = (amd_df.n_ch == 4);
        int maps = four ? 2 : (amd_df.rev >= AMD_DF4) ? AMD_DF_MAX_MAP : 2;
        printf(row++, 0, "D18F0x40=%08x hole=%08x channels=%i fabric ID ch0=%x ch1=%x", (uintptr_t)amd_df.rev_reg,
               (uintptr_t)amd_df.hole_base, (int)amd_df.n_ch, (uintptr_t)amd_df.fabric_id[0],
               (uintptr_t)amd_df.fabric_id[1]);
        prints(row++, 0, "ch map base     limit    ctl      intlv    offset");
        for (int ch = 0; ch < amd_df.n_ch; ch++) {
            for (int m = 0; m < maps; m++) {
                const amd_df_map_t *map = &amd_df.map[ch][m];
                printf(row++, 0, "%i  %i   %08x %08x %08x %08x %08x", ch, m, (uintptr_t)map->base,
                       (uintptr_t)map->limit, (uintptr_t)map->ctl, (uintptr_t)map->intlv, (uintptr_t)map->offset);
            }
        }
        static const char * const name[] = { "base    ", "base sec", "mask    ", "mask sec", "addr cfg" };
        for (int ch = 0; ch < amd_df.n_ch; ch++) {
            const amd_umc_snap_t *umc = &amd_df.umc[ch];
            const uint32_t *regs[] = { umc->base, umc->base_sec, umc->mask, umc->mask_sec, umc->addr_cfg };
            if (four) {
                // Four UMCs (Phoenix): two lines each.
                printf(row++, 0, "UMC%i base: %08x %08x %08x %08x mask 0,2: %08x %08x", ch, (uintptr_t)umc->base[0],
                       (uintptr_t)umc->base[1], (uintptr_t)umc->base[2], (uintptr_t)umc->base[3],
                       (uintptr_t)umc->mask[0], (uintptr_t)umc->mask[2]);
                printf(row++, 0, "UMC%i addr cfg 0,2: %08x %08x CS hash 0/1: %08x %08x", ch,
                       (uintptr_t)umc->addr_cfg[0], (uintptr_t)umc->addr_cfg[2], (uintptr_t)umc->hash_cs[0],
                       (uintptr_t)umc->hash_cs[1]);
                continue;
            }
            for (int i = 0; i < 5; i++) {
                printf(row++, 0, "UMC%i %s CS0-3: %08x %08x %08x %08x", ch, name[i], (uintptr_t)regs[i][0],
                       (uintptr_t)regs[i][1], (uintptr_t)regs[i][2], (uintptr_t)regs[i][3]);
            }
            printf(row++, 0, "UMC%i CS hash 0/1 : %08x %08x", ch, (uintptr_t)umc->hash_cs[0],
                   (uintptr_t)umc->hash_cs[1]);
        }
    } else if (intel_mad.valid || intel_mad.tom != 0) {
        for (int mc = 0; mc < ((intel_mad.layout >= INTEL_MAD_ADL) ? 2 : 1); mc++) {
            const intel_mc_snap_t *regs = &intel_mad.mc[mc];
            if (intel_mad.layout >= INTEL_MAD_ADL) {
                printf(row++, 0, "MC%i (MCHBAR + %x):", mc, (uintptr_t)(0xD800 + mc * 0x10000));
            }
            printf(row++, 0, "MAD_INTER=%08x MAD_INTRA=%08x %08x MAD_DIMM=%08x %08x", (uintptr_t)regs->mad_inter,
                   (uintptr_t)regs->mad_intra[0], (uintptr_t)regs->mad_intra[1],
                   (uintptr_t)regs->mad_dimm[0], (uintptr_t)regs->mad_dimm[1]);
            printf(row++, 0, "CH_HASH=%08x CH_EHASH=%08x MC_HASH=%08x", (uintptr_t)regs->ch_hash,
                   (uintptr_t)regs->ch_ehash, (uintptr_t)regs->mc_hash);
        }
        printf(row++, 0, "TOLUD=%08x layout=%i valid=%i MS_HASH=%08x (read: %i)", (uintptr_t)intel_mad.tolud,
               (int)intel_mad.layout, (int)intel_mad.valid, (uintptr_t)intel_mad.ms_hash,
               (int)(intel_mad.layout == INTEL_MAD_ADL));
        put64(row, prints(row, 0, "TOM="), intel_mad.tom);
        put64(row, prints(row, 24, "TOUUD="), intel_mad.touud);
        row++;
        if (intel_mad.layout < INTEL_MAD_ADL) {
            put64(row, prints(row, 0, "REMAPBASE="), intel_mad.remap_base);
            put64(row, prints(row, 30, "REMAPLIMIT="), intel_mad.remap_limit);
            row++;
        }
    } else {
        prints(row++, 0, "No register snapshot on this platform.");
    }
}

void memctrl_diag_page(int page)
{
    if (page == 1) {
        diag_status_page(2);
    } else {
        diag_register_page(2);
    }
}
#endif
