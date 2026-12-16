// SPDX-License-Identifier: GPL-2.0

#include "simd.h"

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

simd_tier_t simd_tier = SIMD_NONE;

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void simd_init(void)
{
    // The vector kernels use the AltiVec and VSX instructions of POWER8
    // (Power ISA 2.07). The program is built for POWER8 or later, and the
    // startup code makes those facilities available on every CPU.
    simd_tier = SIMD_VSX;
}
