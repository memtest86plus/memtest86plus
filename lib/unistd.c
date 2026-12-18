// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2020-2022 Martin Whitaker.

#include <stdint.h>

#include "cpuid.h"
#include "cpuinfo.h"
#include "io.h"
#include "tsc.h"

#include "unistd.h"

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

#if defined(__i386__)
// Times the delay with PIT channel 2 (1.193182MHz), in slices of 50ms at most.
static void pit_usleep(unsigned int usec)
{
    outb((inb(0x61) & ~0x02) | 0x01, 0x61);
    while (usec > 0) {
        unsigned int slice = usec < 50000 ? usec : 50000;
        unsigned int ticks = (slice * 1193 + 999) / 1000;
        outb(0xb0, 0x43);
        outb(ticks & 0xff, 0x42);
        outb(ticks >> 8, 0x42);
        while ((inb(0x61) & 0x20) == 0) { }
        usec -= slice;
    }
}
#endif

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void usleep(unsigned int usec)
{
    if (clks_per_msec > 0) {
        // If we've measured the CPU speed, we know the TSC is available.
        uint64_t cycles = ((uint64_t)usec * clks_per_msec) / 1000;
        uint64_t t0 = get_tsc();
        do {
#if defined(__x86_64) || defined(__i386__)
            __builtin_ia32_pause();
#elif defined (__loongarch_lp64)
            __asm__ __volatile__ (
              "nop \n\t" \
              "nop \n\t" \
              "nop \n\t" \
              "nop \n\t" \
              "nop \n\t" \
              "nop \n\t" \
              "nop \n\t" \
              "nop \n\t" \
            );
#elif defined(__aarch64__)
            __asm__ __volatile__ ("yield");
#endif
        } while ((get_tsc() - t0) < cycles);
#if defined(__i386__)
    } else if (!cpuid_info.flags.rdtsc) {
        pit_usleep(usec);
#endif
    } else {
        // Highly inaccurate, but should give *at least* the requested delay
        volatile uint64_t count = (uint64_t)usec * 1000;
        while (count > 0) {
            count--;
        }
    }
}

void sleep(unsigned int sec)
{
    while (sec > 0) {
        usleep(1000000);
        sec--;
    }
}
