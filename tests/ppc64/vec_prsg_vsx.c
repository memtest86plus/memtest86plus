// SPDX-License-Identifier: GPL-2.0
//
// VSX kernels for the PRSG vector fill/check primitives. See
// tests/vec_prsg.h for the kernel contract and tests/vec_prsg.c for the
// dispatch wrappers and scalar fallbacks.
//
// The kernels are written in inline assembly, using the vector instructions
// of POWER8 (Power ISA 2.07), which is the first to have the 64-bit element
// shifts and compare. The rest of the program is built without vector code,
// so the compiler never uses the vector registers, and we don't need to tell
// it which ones we change. We only use the registers that don't overlap the
// floating point registers (VR0 to VR31, which are VSR32 to VSR63).
//
// A vector block is VEC_LANES(4) x 64-bit = 256 bits = two 128-bit vector
// registers (v0 = {lane0,lane1}, v1 = {lane2,lane3}), matching the NEON and
// SSE2 layouts.
//
// Forward xorshift:  x ^= x << 13;  x ^= x >> 7;  x ^= x << 17;
// The backward step inverts each stage in reverse order by repeated squaring:
// y = x ^ (x << s) is undone by x = y; x ^= x << s; x ^= x << 2s; x ^= x << 4s;
// ... doubling the shift until it exceeds the word width.
//
// Memory is read and written with lxvd2x and stxvd2x, which don't need the
// address to be aligned. On a little-endian CPU they swap the two 64-bit
// elements over, but each element has the right value, and as we use them
// for both the lane states and the test words, the lanes stay matched up.
// There is no non-temporal store to use here: pushing the data out to DRAM
// between sweeps is done by flush_caches() / cache_flush().

#if defined(__powerpc64__)

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vec_prsg.h"

// The registers that hold the shift counts. A shift uses the low 6 bits of
// each 64-bit element of the count. The splat instruction can only set each
// 32-bit element to a value from -16 to 15, so the larger counts are sums.

#define V_13    "10"
#define V_7     "11"
#define V_17    "12"
#define V_34    "13"
#define V_14    "14"
#define V_28    "15"
#define V_56    "16"
#define V_26    "17"
#define V_52    "18"

// Sets the shift counts used by the forward step, using register 4.
#define VSX_SET_FWD_COUNTS                               \
        "vspltisw " V_13 ", 13                    \n\t"  \
        "vspltisw " V_7  ", 7                     \n\t"  \
        "vspltisw 4, 4                            \n\t"  \
        "vadduwm  " V_17 ", " V_13 ", 4           \n\t"

// Sets the shift counts used by the backward step, using register 4.
#define VSX_SET_BACK_COUNTS                              \
        VSX_SET_FWD_COUNTS                               \
        "vadduwm  " V_34 ", " V_17 ", " V_17 "    \n\t"  \
        "vspltisw " V_14 ", 14                    \n\t"  \
        "vadduwm  " V_28 ", " V_14 ", " V_14 "    \n\t"  \
        "vadduwm  " V_56 ", " V_28 ", " V_28 "    \n\t"  \
        "vadduwm  " V_26 ", " V_13 ", " V_13 "    \n\t"  \
        "vadduwm  " V_52 ", " V_26 ", " V_26 "    \n\t"

// One xorshift stage, x ^= x <op> count, on the two 64-bit lanes in state
// register s, using t as a scratch register. Applied with a doubled count,
// it is also one stage of the repeated-squaring inverse.
#define VSX_STAGE(s, t, op, count)                       \
        op "   " t ", " s ", " count "            \n\t"  \
        "vxor  " s ", " s ", " t "                \n\t"

// One forward xorshift step (x ^= x<<13; x ^= x>>7; x ^= x<<17).
#define VSX_STEP_FWD(s, t)           \
        VSX_STAGE(s, t, "vsld", V_13) \
        VSX_STAGE(s, t, "vsrd", V_7)  \
        VSX_STAGE(s, t, "vsld", V_17)

// One backward xorshift step: inverts <<17, >>7, <<13 in that order.
#define VSX_STEP_BACK(s, t)          \
        VSX_STAGE(s, t, "vsld", V_17) \
        VSX_STAGE(s, t, "vsld", V_34) \
        VSX_STAGE(s, t, "vsrd", V_7)  \
        VSX_STAGE(s, t, "vsrd", V_14) \
        VSX_STAGE(s, t, "vsrd", V_28) \
        VSX_STAGE(s, t, "vsrd", V_56) \
        VSX_STAGE(s, t, "vsld", V_13) \
        VSX_STAGE(s, t, "vsld", V_26) \
        VSX_STAGE(s, t, "vsld", V_52)

// Loads or stores vector registers a and b (given as VSX register numbers,
// which are 32 more than their vector register numbers) from or to the 32
// bytes at the address in base. Register 9 must hold 16.
#define VSX_LOAD(a, b, base)                             \
        "lxvd2x  " a ", 0, " base "               \n\t"  \
        "lxvd2x  " b ", 9, " base "               \n\t"

#define VSX_STORE(a, b, base)                            \
        "stxvd2x " a ", 0, " base "               \n\t"  \
        "stxvd2x " b ", 9, " base "               \n\t"

void vec_fill_vsx(vec_state_t *st, testword_t *p, size_t nblocks, bool splat)
{
    size_t i = 0;

    __asm__ __volatile__ (
        ".machine push                            \n\t"
        ".machine power8                          \n\t"
        "li    9, 16                              \n\t"
        VSX_SET_FWD_COUNTS
        VSX_LOAD("32", "33", "%[st]")
        "0:                                       \n\t"
        VSX_STORE("32", "33", "%[p]")
        "cmpwi %[splat], 0                        \n\t"
        "bne   1f                                 \n\t"
        VSX_STEP_FWD("0", "4")
        VSX_STEP_FWD("1", "4")
        "1:                                       \n\t"
        "addi  %[p], %[p], 32                     \n\t"
        "addi  %[i], %[i], 1                      \n\t"
        "cmpld %[i], %[n]                         \n\t"
        "blt   0b                                 \n\t"
        VSX_STORE("32", "33", "%[st]")
        ".machine pop                             \n\t"
        : [p] "+b" (p), [i] "+b" (i)
        : [st] "b" (st), [n] "r" (nblocks), [splat] "r" ((uint32_t)splat)
        : "r9", "cr0", "memory"
    );
}

size_t vec_scan_fwd_vsx(vec_state_t *st, testword_t *p, size_t nblocks, bool splat)
{
    size_t done = 0;

    __asm__ __volatile__ (
        ".machine push                            \n\t"
        ".machine power8                          \n\t"
        "li    9, 16                              \n\t"
        VSX_SET_FWD_COUNTS
        VSX_LOAD("32", "33", "%[st]")
        "0:                                       \n\t"
        VSX_LOAD("34", "35", "%[p]")
        "vcmpequd. 2, 2, 0                        \n\t"    // sets CR6 "less than" iff both lanes matched
        "bge   6, 2f                              \n\t"
        "vcmpequd. 3, 3, 1                        \n\t"
        "bge   6, 2f                              \n\t"
        "vnor  2, 0, 0                            \n\t"    // complement = ~state
        "vnor  3, 1, 1                            \n\t"
        VSX_STORE("34", "35", "%[p]")
        "cmpwi %[splat], 0                        \n\t"
        "bne   1f                                 \n\t"
        VSX_STEP_FWD("0", "4")
        VSX_STEP_FWD("1", "4")
        "1:                                       \n\t"
        "addi  %[p], %[p], 32                     \n\t"
        "addi  %[done], %[done], 1                \n\t"
        "cmpld %[done], %[n]                      \n\t"
        "blt   0b                                 \n\t"
        "2:                                       \n\t"
        VSX_STORE("32", "33", "%[st]")
        ".machine pop                             \n\t"
        : [p] "+b" (p), [done] "+b" (done)
        : [st] "b" (st), [n] "r" (nblocks), [splat] "r" ((uint32_t)splat)
        : "r9", "cr0", "cr6", "memory"
    );
    return done;
}

size_t vec_scan_rev_vsx(vec_state_t *st, testword_t *q, size_t nblocks, bool splat)
{
    size_t done = 0;

    __asm__ __volatile__ (
        ".machine push                            \n\t"
        ".machine power8                          \n\t"
        "li    9, 16                              \n\t"
        VSX_SET_BACK_COUNTS
        VSX_LOAD("32", "33", "%[st]")
        "0:                                       \n\t"
        "cmpwi %[splat], 0                        \n\t"
        "bne   1f                                 \n\t"
        VSX_STEP_BACK("0", "4")
        VSX_STEP_BACK("1", "4")
        "1:                                       \n\t"
        "vnor  2, 0, 0                            \n\t"    // expected = ~state
        "vnor  3, 1, 1                            \n\t"
        VSX_LOAD("38", "39", "%[q]")
        "vcmpequd. 6, 6, 2                        \n\t"    // sets CR6 "less than" iff both lanes matched
        "bge   6, 2f                              \n\t"
        "vcmpequd. 7, 7, 3                        \n\t"
        "bge   6, 2f                              \n\t"
        VSX_STORE("32", "33", "%[q]")                      // restore the original pattern
        "addi  %[q], %[q], -32                    \n\t"
        "addi  %[done], %[done], 1                \n\t"
        "cmpld %[done], %[n]                      \n\t"
        "blt   0b                                 \n\t"
        "2:                                       \n\t"
        VSX_STORE("32", "33", "%[st]")
        ".machine pop                             \n\t"
        : [q] "+b" (q), [done] "+b" (done)
        : [st] "b" (st), [n] "r" (nblocks), [splat] "r" ((uint32_t)splat)
        : "r9", "cr0", "cr6", "memory"
    );
    return done;
}

#endif // __powerpc64__
