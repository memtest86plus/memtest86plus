// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2004-2023 Sam Demeulemeester
//
// ------------------------
//
// Platform-specific code for Intel Alder Lake CPUs (ADL-S)
//

#include "cpuinfo.h"
#include "memctrl.h"
#include "msr.h"
#include "pci.h"
#include "vmem.h"

#include "imc.h"

#define ADL_MMR_BASE_REG_LOW    0x48
#define ADL_MMR_BASE_REG_HIGH   0x4C

#define ADL_MMR_WINDOW_RANGE    (1UL << 17)
#define ADL_MMR_BASE_MASK       0x3FFFFFE0000

#define ADL_MMR_MC1_OFFSET      0x10000
#define ADL_MMR_CH1_OFFSET      0x800

#define ADL_MMR_IC_DECODE       0xD800
#define ADL_MMR_CH0_DIMM_REG    0xD80C
#define ADL_MMR_MC0_REG         0xE000
#define ADL_MMR_ODT_TCL_REG     0xE070
#define ADL_MMR_MC_INIT_REG     0xE454

#define ADL_MMR_SA_PERF_REG     0x5918
#define ADL_MMR_MC_BIOS_REG     0x5E04
#define ADL_MMR_BLCK_REG        0x5F60

#define ADL_MMR_MAD_INTER       0xD800
#define ADL_MMR_MAD_INTRA_CH0   0xD804
#define ADL_MMR_MAD_INTRA_CH1   0xD808
#define ADL_MMR_MAD_CHAN0       0xD80C
#define ADL_MMR_MAD_CHAN1       0xD810
#define ADL_MMR_CHANNEL_HASH    0xD824
#define ADL_MMR_CHANNEL_EHASH   0xD828
#define ADL_MMR_MAD_MC_HASH     0xD9B8
#define ADL_MMR_MS_HASH         0x7268

#define ADL_PCI_TOM             0xA0
#define ADL_PCI_TOUUD           0xA8
#define ADL_PCI_TOLUD           0xBC

static uint32_t mch_read32(uintptr_t addr)
{
    return *(volatile uint32_t *)addr;
}

static uint64_t pci_read64(int reg)
{
    return pci_config_read32(0, 0, 0, reg) | (uint64_t)pci_config_read32(0, 0, 0, reg + 4) << 32;
}

// DIMM decoder registers (655259, MS_HASH: 767626; ARL: Linux igen6).
void get_mad_intel_adl(uintptr_t mchbar_addr, intel_mad_layout_t layout)
{
    intel_mad.layout = layout;
    if (layout == INTEL_MAD_ADL) {
        intel_mad.ms_hash = mch_read32(mchbar_addr + ADL_MMR_MS_HASH);
    }
    for (int mc = 0; mc < 2; mc++) {
        uintptr_t base = mchbar_addr + mc * ADL_MMR_MC1_OFFSET;
        intel_mc_snap_t *regs = &intel_mad.mc[mc];

        // An absent MC reads all ones: left empty.
        if (mch_read32(base + ADL_MMR_MAD_CHAN0) == 0xFFFFFFFF) {
            continue;
        }
        regs->mad_inter    = mch_read32(base + ADL_MMR_MAD_INTER);
        regs->mad_intra[0] = mch_read32(base + ADL_MMR_MAD_INTRA_CH0);
        regs->mad_intra[1] = mch_read32(base + ADL_MMR_MAD_INTRA_CH1);
        regs->mad_dimm[0]  = mch_read32(base + ADL_MMR_MAD_CHAN0);
        regs->mad_dimm[1]  = mch_read32(base + ADL_MMR_MAD_CHAN1);
        regs->ch_hash      = mch_read32(base + ADL_MMR_CHANNEL_HASH);
        regs->ch_ehash     = mch_read32(base + ADL_MMR_CHANNEL_EHASH);
        regs->mc_hash      = mch_read32(base + ADL_MMR_MAD_MC_HASH);
    }
    intel_mad.tom    = pci_read64(ADL_PCI_TOM);
    intel_mad.touud  = pci_read64(ADL_PCI_TOUUD);
    intel_mad.tolud  = pci_config_read32(0, 0, 0, ADL_PCI_TOLUD);
    intel_mad.valid  = intel_mad_view(&intel_mad, &imc_view);
}

void get_imc_config_intel_adl(void)
{
    uint64_t mmio_reg;
    uint32_t cha, chb, offset;
    float bclk;
    uintptr_t *ptr;
    uint32_t *ptr32;

    // Get Memory Mapped Register Base Address (Enable MMIO if needed)
    mmio_reg = pci_config_read32(0, 0, 0, ADL_MMR_BASE_REG_LOW);
    if (!(mmio_reg & 0x1)) {
        pci_config_write32( 0, 0, 0, ADL_MMR_BASE_REG_LOW, mmio_reg | 1);
        mmio_reg = pci_config_read32(0, 0, 0, ADL_MMR_BASE_REG_LOW);
        if (!(mmio_reg & 0x1)) return;
    }

    mmio_reg |= (uint64_t)pci_config_read32(0, 0, 0, ADL_MMR_BASE_REG_HIGH) << 32;
    mmio_reg &= ADL_MMR_BASE_MASK;

#ifndef __x86_64__
    if (mmio_reg >= (1ULL << 32)) return;    // MMIO is outside reachable range (> 32bit)
#endif

    uintptr_t mchbar_addr = map_region(mmio_reg, ADL_MMR_WINDOW_RANGE, false);

    get_mad_intel_adl(mchbar_addr, INTEL_MAD_ADL);

    // Get channel configuration & IMC width
    cha = *(uintptr_t*)(mchbar_addr + ADL_MMR_CH0_DIMM_REG);
    cha = ~cha ? (((cha >> 16) & 0x7F) + (cha & 0x7F)) : 0;

    chb = *(uintptr_t*)(mchbar_addr + ADL_MMR_CH0_DIMM_REG + ADL_MMR_MC1_OFFSET);
    chb = ~chb ? (((chb >> 16) & 0x7F) + (chb & 0x7F)) : 0;

    offset = cha ? 0x0 : ADL_MMR_MC1_OFFSET;
    imc.width = (cha && chb) ? 128 : 64;

    // Get Memory Type (LPDDR5 timings are in WCK cycles)
    switch (*(uintptr_t*)(mchbar_addr + offset + ADL_MMR_IC_DECODE) & 0x7) {
      case 1:
        imc.type = "DDR5";
        break;
      case 2:
        imc.type = "LPDDR5";
        break;
      case 3:
        imc.type = "LPDDR4";
        break;
      default:
        imc.type = "DDR4";
        break;
    }

    // Get SoC Base Clock
    ptr = (uintptr_t*)(mchbar_addr + ADL_MMR_BLCK_REG);
    bclk = (*ptr & 0xFFFFFFFF) / 1000.0f;

    // Get Memory Clock (QClk), apply Gear & clock ratio
    ptr = (uintptr_t*)(mchbar_addr + ADL_MMR_SA_PERF_REG);
    imc.freq = ((*ptr >> 2) & 0xFF) * bclk;

    ptr = (uintptr_t*)(mchbar_addr + ADL_MMR_MC_BIOS_REG);
    imc.freq <<= (*ptr >> 12) & 0x3;

    if ((*ptr & 0xF00) == 0) {
        imc.freq *= 133.34f / 100.0f;
    }

    // Get DRAM Timings
    ptr = (uintptr_t*)(mchbar_addr + offset + ADL_MMR_ODT_TCL_REG);
    imc.tCL = (*ptr >> 16) & 0x7F;

    ptr = (uintptr_t*)(mchbar_addr + offset + ADL_MMR_MC0_REG);
    imc.tRP = *ptr & 0xFF;

    ptr32 = (uint32_t*)((uintptr_t)mchbar_addr + offset + ADL_MMR_MC0_REG + 4);
    imc.tRAS = (*ptr32 >> 10) & 0x1FF;
    imc.tRCD = (*ptr32 >> 19) & 0xFF;
}
