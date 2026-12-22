// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_REGISTERS_H
#define PPC64_REGISTERS_H
/**
 * \file
 *
 * Provides definitions of, and access to, the PowerPC (ppc64le) special
 * purpose registers used by Memtest86+. This file is also included by
 * assembler code.
 */

// Machine state register bits.

#define MSR_LE          0x0001      // little-endian mode
#define MSR_RI          0x0002      // recoverable interrupt
#define MSR_DR          0x0010      // data address translation
#define MSR_IR          0x0020      // instruction address translation
#define MSR_ME          0x1000      // machine check enable
#define MSR_FP          0x2000      // floating point available
#define MSR_EE          0x8000      // external interrupt enable
#define MSR_VSX         0x00800000  // vector-scalar (VSX) facility available
#define MSR_VEC         0x02000000  // vector (AltiVec) facility available

// Machine check status. These bits of SRR1 and DSISR say that a machine check
// was caused by a load or store, and that the cause was an uncorrectable
// error in the memory it accessed.

#define SRR1_MC_LOADSTORE       0x00200000
#define DSISR_MC_UE             0x00008000

// Special purpose register numbers.

#define SPR_XER         1
#define SPR_LR          8
#define SPR_CTR         9
#define SPR_AMR         13
#define SPR_DSISR       18
#define SPR_DAR         19
#define SPR_SRR0        26
#define SPR_SRR1        27
#define SPR_PIDR        48
#define SPR_IAMR        61
#define SPR_TB          268
#define SPR_SPRG0       272
#define SPR_SPRG1       273
#define SPR_SPRG2       274
#define SPR_PVR         287
#define SPR_HDSISR      306
#define SPR_HDAR        307
#define SPR_HSRR0       314
#define SPR_HSRR1       315
#define SPR_LPCR        318
#define SPR_LPIDR       319
#define SPR_PTCR        464
#define SPR_PIR         1023

// Logical partitioning control register bits.

#define LPCR_HR         0x00100000  // host uses the radix MMU
#define LPCR_UPRT       0x00400000  // use process tables
#define LPCR_AIL        0x01800000  // alternate interrupt location
#define LPCR_HAIL       0x04000000  // the same, for hypervisor interrupts (POWER10 on)

// Processor version register (PVR) version field values.

#define PVR_VERSION(pvr)    (((pvr) >> 16) & 0xFFFF)

#define PVR_POWER8E     0x004B
#define PVR_POWER8NVL   0x004C
#define PVR_POWER8      0x004D
#define PVR_POWER9      0x004E
#define PVR_POWER9P     0x004F
#define PVR_POWER10     0x0080
#define PVR_POWER11     0x0082

#ifndef __ASSEMBLY__

#include <stdint.h>

#define read_spr(spr)                               \
    ({                                              \
        uint64_t value;                             \
        __asm__ __volatile__ ("mfspr %0, %1"        \
            : "=r" (value)                          \
            : "i" (spr)                             \
        );                                          \
        value;                                      \
    })

#define write_spr(value, spr)                       \
    __asm__ __volatile__ ("mtspr %1, %0"            \
        : /* no outputs */                          \
        : "r" ((uint64_t)(value)),                  \
          "i" (spr)                                 \
    )

#endif // __ASSEMBLY__

#endif // PPC64_REGISTERS_H
