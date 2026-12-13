// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2004-2026 Sam Demeulemeester
//
// ------------------------
//
// Platform-specific code for Intel Nova Lake (NVL) CPUs
//

#include "cpuinfo.h"
#include "memctrl.h"
#include "pci.h"
#include "vmem.h"

#include "imc.h"

#define NVL_MMR_BASE_REG_LOW    0x48
#define NVL_MMR_BASE_REG_HIGH   0x4C

#define NVL_MMR_WINDOW_RANGE    (1UL << 17)
#define NVL_MMR_BASE_MASK       0x3FFFFFE0000

#define NVL_MMR_MC1_OFFSET      0x10000
#define NVL_MMR_CH1_OFFSET      0x800

#define NVL_MMR_IC_DECODE       0xD800
#define NVL_MAD_CH0_SIZE_MASK   0x0000FF00  // In 512 MB units
#define NVL_MAD_CH1_SIZE_MASK   0x00FF0000

#define NVL_MMR_CH0_PRE_REG     0xE000
#define NVL_MMR_CH0_CAS_REG     0xE070
#define NVL_MMR_CH0_ACT_REG     0xE138

#define NVL_MMR_QCLK_REG        0x12920

#define NVL_MMR_MAD_INTRA       0xD804
#define NVL_MMR_CH_HASH         0xD824
#define NVL_MMR_CH_EHASH        0xD828
#define NVL_MMR_MC_HASH         0xD9B8
#define NVL_MMR_MEM_CONFIG      0x12904  // DDR type in [8:6], 1 = DDR5

#define NVL_PCI_TOM             0xA0
#define NVL_PCI_TOUUD           0xA8
#define NVL_PCI_TOLUD           0xBC

void get_imc_config_intel_nvl(void)
{
    uint64_t mmio_reg;
    uint32_t cha, chb, offset;
    uint32_t tmp;

    // Get Memory Mapped Register Base Address (Enable MMIO if needed)
    mmio_reg = pci_config_read32(0, 0, 0, NVL_MMR_BASE_REG_LOW);
    if (!(mmio_reg & 0x1)) {
        pci_config_write32( 0, 0, 0, NVL_MMR_BASE_REG_LOW, mmio_reg | 1);
        mmio_reg = pci_config_read32(0, 0, 0, NVL_MMR_BASE_REG_LOW);
        if (!(mmio_reg & 0x1)) return;
    }

    mmio_reg |= (uint64_t)pci_config_read32(0, 0, 0, NVL_MMR_BASE_REG_HIGH) << 32;
    mmio_reg &= NVL_MMR_BASE_MASK;

#ifndef __x86_64__
    if (mmio_reg >= (1ULL << 32)) return;    // MMIO is outside reachable range (> 32bit)
#endif

    uintptr_t mchbar_addr = map_region(mmio_reg, NVL_MMR_WINDOW_RANGE, false);

    // DIMM decoder registers (Linux igen6), DDR5 only. An absent MC reads all ones: left empty.
    if (((*(uint32_t*)(mchbar_addr + NVL_MMR_MEM_CONFIG) >> 6) & 0x7) == 1) {
        intel_mad.layout = INTEL_MAD_NVL;
        for (int mc = 0; mc < 2; mc++) {
            uintptr_t base = mchbar_addr + mc * NVL_MMR_MC1_OFFSET;
            intel_mc_snap_t *regs = &intel_mad.mc[mc];

            if (*(uint32_t*)(base + NVL_MMR_IC_DECODE) == 0xFFFFFFFF) {
                continue;
            }
            regs->mad_inter    = *(uint32_t*)(base + NVL_MMR_IC_DECODE);
            regs->mad_intra[0] = *(uint32_t*)(base + NVL_MMR_MAD_INTRA);
            regs->mad_intra[1] = *(uint32_t*)(base + NVL_MMR_MAD_INTRA + 4);
            regs->ch_hash      = *(uint32_t*)(base + NVL_MMR_CH_HASH);
            regs->ch_ehash     = *(uint32_t*)(base + NVL_MMR_CH_EHASH);
            regs->mc_hash      = *(uint32_t*)(base + NVL_MMR_MC_HASH);
        }
        intel_mad.tom   = pci_config_read32(0, 0, 0, NVL_PCI_TOM)
                        | (uint64_t)pci_config_read32(0, 0, 0, NVL_PCI_TOM + 4) << 32;
        intel_mad.touud = pci_config_read32(0, 0, 0, NVL_PCI_TOUUD)
                        | (uint64_t)pci_config_read32(0, 0, 0, NVL_PCI_TOUUD + 4) << 32;
        intel_mad.tolud = pci_config_read32(0, 0, 0, NVL_PCI_TOLUD);
        intel_mad.valid = intel_mad_view(&intel_mad, &imc_view);
    }

    // Get channel configuration & IMC width
    cha = *(uint32_t*)(mchbar_addr + NVL_MMR_IC_DECODE);
    cha = ~cha ? !!(cha & NVL_MAD_CH0_SIZE_MASK) + !!(cha & NVL_MAD_CH1_SIZE_MASK) : 0;

    chb = *(uint32_t*)(mchbar_addr + NVL_MMR_IC_DECODE + NVL_MMR_MC1_OFFSET);
    chb = ~chb ? !!(chb & NVL_MAD_CH0_SIZE_MASK) + !!(chb & NVL_MAD_CH1_SIZE_MASK) : 0;

    offset = cha ? 0x0 : NVL_MMR_MC1_OFFSET;
    imc.width = (cha + chb) * 32;

    // Channel 0 may be empty
    tmp = *(uint32_t*)(mchbar_addr + offset + NVL_MMR_IC_DECODE);
    if (!(tmp & NVL_MAD_CH0_SIZE_MASK) && (tmp & NVL_MAD_CH1_SIZE_MASK)) {
        offset += NVL_MMR_CH1_OFFSET;
    }

    // NVL only supports DDR5
    imc.type = "DDR5";

    // Get Memory Clock ratio & gear 4
    tmp = *(uint32_t*)(mchbar_addr + NVL_MMR_QCLK_REG);
    imc.freq = (uint16_t)((200.0f / 3.0f) * (tmp & 0xFF) * (((tmp >> 8) & 1) + 1) + 0.5f);

    // Get DRAM Timings
    imc.tCL  = (*(uint32_t*)(mchbar_addr + offset + NVL_MMR_CH0_CAS_REG) >> 16) & 0x7F;
    imc.tRCD = (*(uint32_t*)(mchbar_addr + offset + NVL_MMR_CH0_ACT_REG) >> 22) & 0xFF;
    imc.tRP  =  *(uint32_t*)(mchbar_addr + offset + NVL_MMR_CH0_PRE_REG) & 0xFF;
    imc.tRAS = (*(uint32_t*)(mchbar_addr + offset + NVL_MMR_CH0_PRE_REG + 4) >> 13) & 0x1FF;
}
