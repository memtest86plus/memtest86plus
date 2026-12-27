// SPDX-License-Identifier: GPL-2.0
//
// The compiler support functions needed with -march=i386, where gcc can
// use neither cmpxchg nor (as lib/div64.c does) the FPU.
//
// Copyright (C) 2026 Sam Demeulemeester

#include <stdbool.h>
#include <stdint.h>

#define CAP_486     0x02

extern uint8_t i386_caps;   // set by compat/insn.S before main() is called

uint64_t __udivdi3(uint64_t num, uint64_t den)
{
    if (((num | den) >> 32) == 0 && den != 0) {
        return (uint32_t)num / (uint32_t)den;
    }

    uint64_t quot = 0;
    uint64_t rem  = 0;
    for (int i = 0; i < 64; i++) {
        bool carry = rem >> 63;
        rem = (rem << 1) | (num >> 63);
        num  <<= 1;
        quot <<= 1;
        if (carry || rem >= den) {
            rem -= den;
            quot |= 1;
        }
    }
    return quot;
}

// A 386 never runs more than one CPU here, so it doesn't need the lock.

bool __sync_bool_compare_and_swap_1(volatile void *ptr, uint8_t old_val, uint8_t new_val)
{
    volatile uint8_t *p = ptr;

    if (i386_caps & CAP_486) {
        uint8_t prev;
        __asm__ __volatile__ ("lock cmpxchgb %2, %1"
            : "=a" (prev),
              "+m" (*p)
            : "q"  (new_val),
              "0"  (old_val)
            : "memory"
        );
        return prev == old_val;
    }
    if (*p != old_val) {
        return false;
    }
    *p = new_val;
    return true;
}

uint32_t __sync_sub_and_fetch_4(volatile void *ptr, uint32_t val)
{
    volatile uint32_t *p = ptr;

    if (i386_caps & CAP_486) {
        uint32_t prev = -val;
        __asm__ __volatile__ ("lock xaddl %0, %1"
            : "+r" (prev),
              "+m" (*p)
            :
            : "memory"
        );
        return prev - val;
    }
    return *p -= val;
}

// gcc drops 'weak' when it calls this, so only the first three arguments can be used.

bool __atomic_compare_exchange_4(volatile void *ptr, void *expected, uint32_t desired, bool weak, int success,
                                 int failure)
{
    volatile uint32_t *p = ptr;
    uint32_t *e = expected;
    (void)weak; (void)success; (void)failure;

    if (i386_caps & CAP_486) {
        uint32_t prev;
        __asm__ __volatile__ ("lock cmpxchgl %2, %1"
            : "=a" (prev),
              "+m" (*p)
            : "r"  (desired),
              "0"  (*e)
            : "memory"
        );
        if (prev == *e) {
            return true;
        }
        *e = prev;
        return false;
    }
    if (*p != *e) {
        *e = *p;
        return false;
    }
    *p = desired;
    return true;
}

uint64_t __atomic_load_8(const volatile void *ptr, int order)
{
    const volatile uint32_t *p = ptr;
    uint32_t lo, hi;
    (void)order;

    do {
        hi = p[1];
        lo = p[0];
    } while (hi != p[1]);

    return (uint64_t)hi << 32 | lo;
}
