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
