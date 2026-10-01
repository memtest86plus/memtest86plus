// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) CPU information.

#include <stdint.h>

#include "cpuid.h"

#include "cpuinfo.h"

#include "fdtsetup.h"

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

const char  *cpu_model = "";    // static init required: creates the reloc record that rebases it

int         l1_cache = 0;
int         l2_cache = 0;
int         l3_cache = 0;

uint32_t    l1_cache_speed  = 0;
uint32_t    l2_cache_speed  = 0;
uint32_t    l3_cache_speed  = 0;
uint32_t    ram_speed = 0;

uint32_t    clks_per_msec = 0;
uint32_t    cpu_clk_mhz = 0;

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void cpuinfo_init(void)
{
    // The cache sizes are given by the device tree.
    l1_cache = fdt_platform.l1_cache_kb;
    l2_cache = fdt_platform.l2_cache_kb;
    l3_cache = fdt_platform.l3_cache_kb;

    cpu_model = cpuid_info.brand_id.str;
}

void membw_init(void)
{
    // Memory bandwidth measurement is not supported yet on PowerPC.
}
