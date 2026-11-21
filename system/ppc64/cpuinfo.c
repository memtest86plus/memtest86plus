// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) CPU information.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boot.h"
#include "config.h"
#include "cpuid.h"
#include "memsize.h"
#include "pmem.h"
#include "registers.h"
#include "tsc.h"

#include "cpuinfo.h"

#include "fdtsetup.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// The lowest address used for the memory bandwidth measurement.

#define BENCH_MIN_START_ADR     0x10000000  // 256MB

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
// Private Functions
//------------------------------------------------------------------------------

// Makes the vector (AltiVec) instructions available to the calling CPU, or
// unavailable again. The rest of the program is built not to use them.
static void set_vector_facility(bool enable)
{
    uint64_t msr;
    __asm__ __volatile__ ("mfmsr %0" : "=r" (msr));
    if (enable) {
        msr |= MSR_VEC;
    } else {
        msr &= ~(uint64_t)MSR_VEC;
    }
    __asm__ __volatile__ ("mtmsrd %0\n" "isync" : : "r" (msr) : "memory");
}

// Copies wlen * 64 bytes from src to dst, which must both be 16 byte aligned.
// With wlen == 0, just executes the loop entry/exit overhead.
//
// This uses vector instructions, which every CPU we support has (they were
// introduced long before POWER8), to move 16 bytes at a time. The vector
// registers are separate from the floating point registers, so we don't
// disturb anything the compiler might be using.
static inline void copy_block(uintptr_t src, uintptr_t dst, uintptr_t wlen)
{
    __asm__ __volatile__ (
        ".machine push\n\t"
        ".machine power8\n\t"
        "cmpdi  %2, 0\n\t"
        "beq    2f\n\t"
        "mtctr  %2\n\t"
        "li     6, 16\n\t"
        "li     7, 32\n\t"
        "li     8, 48\n\t"
        "1:\n\t"
        "lvx    0, 0, %0\n\t"
        "lvx    1, 6, %0\n\t"
        "lvx    2, 7, %0\n\t"
        "lvx    3, 8, %0\n\t"
        "stvx   0, 0, %1\n\t"
        "stvx   1, 6, %1\n\t"
        "stvx   2, 7, %1\n\t"
        "stvx   3, 8, %1\n\t"
        "addi   %0, %0, 64\n\t"
        "addi   %1, %1, 64\n\t"
        "bdnz   1b\n\t"
        "2:\n\t"
        ".machine pop\n\t"
        : "+b" (src), "+b" (dst)
        : "r" (wlen)
        : "r6", "r7", "r8", "ctr", "cr0", "memory"
    );
}

static uint32_t memspeed(uintptr_t src, uint32_t len, int iter)
{
    uintptr_t dst;
    uintptr_t wlen;
    uint64_t start_time, end_time, run_time_clk, overhead;
    int i;

    // get_tsc() counts timebase ticks, as does clks_per_msec.
    if (clks_per_msec == 0) {
        return 0;
    }

    dst = src + len;

    wlen = len / 64;
    // Get number of clock cycles due to overhead
    start_time = get_tsc();
    for (i = 0; i < iter; i++) {
        copy_block(src, dst, 0);
    }
    end_time = get_tsc();

    overhead = (end_time - start_time);

    // Prime the cache
    copy_block(src, dst, wlen);

    // Copy these bytes
    start_time = get_tsc();
    for (i = 0; i < iter; i++) {
        copy_block(src, dst, wlen);
    }
    end_time = get_tsc();
    if ((end_time - start_time) > overhead) {
        run_time_clk = (end_time - start_time) - overhead;
    } else {
        return 0;
    }

    run_time_clk = (((uint64_t)len * iter) / (double)run_time_clk) * clks_per_msec * 2;

    return run_time_clk;
}

static void measure_memory_bandwidth(void)
{
    uintptr_t bench_start_adr = 0;
    size_t mem_test_len;

    if (l3_cache) {
        mem_test_len = 4*l3_cache*1024;
    } else if (l2_cache) {
        mem_test_len = 4*l2_cache*1024;
    } else {
        return; // If we're not able to detect L2, don't start benchmark
    }

    // Locate enough free space for testing.
    for (int i = 0; i < pm_map_size; i++) {
        uintptr_t try_start = pm_map[i].start << PAGE_SHIFT;
        uintptr_t try_end   = try_start + mem_test_len * 2;

        // No start address below BENCH_MIN_START_ADR
        if (try_start < BENCH_MIN_START_ADR) {
            if ((pm_map[i].end << PAGE_SHIFT) >= (BENCH_MIN_START_ADR + mem_test_len * 2)) {
                try_start = BENCH_MIN_START_ADR;
                try_end   = BENCH_MIN_START_ADR + mem_test_len * 2;
            } else {
                continue;
            }
        }

        // Avoid the memory region where the program is currently located.
        if (try_start < (uintptr_t)_end && try_end > (uintptr_t)_start) {
            try_start = (uintptr_t)_end;
            try_end   = try_start + mem_test_len * 2;
        }

        uintptr_t end_limit = pm_map[i].end << PAGE_SHIFT;
        if (try_end <= end_limit) {
            bench_start_adr = try_start;
            break;
        }
    }

    if (bench_start_adr == 0) {
        return;
    }

    set_vector_facility(true);

    // Measure L1 BW using 1/3rd of the total L1 cache size
    if (l1_cache) {
        l1_cache_speed = memspeed(bench_start_adr, (l1_cache/3)*1024, 50);
    }

    // Measure L2 BW using half the L2 cache size
    if (l2_cache) {
        l2_cache_speed = memspeed(bench_start_adr, l2_cache/2*1024, 50);
    }

    // Measure L3 BW using half the L3 cache size
    if (l3_cache) {
        l3_cache_speed = memspeed(bench_start_adr, l3_cache/2*1024, 50);
    }

    // Measure RAM BW
    ram_speed = memspeed(bench_start_adr, mem_test_len, 25);

    set_vector_facility(false);
}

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
    if (enable_bench) {
        measure_memory_bandwidth();
    }
}
