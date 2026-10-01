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
    // There are no vector (VSX) kernels for this architecture yet, and the
    // startup code doesn't enable the vector facilities, so use the scalar
    // code paths.
    simd_tier = SIMD_NONE;
}
