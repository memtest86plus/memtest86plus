// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) CPU identification via the processor version register.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cpuid.h"

#include "fdtsetup.h"
#include "registers.h"

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

cpuid_info_t cpuid_info;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    size_t i = 0;
    while (i < dst_size - 1 && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void cpuid_init(void)
{
    uint32_t pvr = (uint32_t)read_spr(SPR_PVR);

    const char *brand;
    switch (PVR_VERSION(pvr)) {
      case PVR_POWER8E:
      case PVR_POWER8NVL:
      case PVR_POWER8:
        brand = "IBM POWER8";
        break;
      case PVR_POWER9:
      case PVR_POWER9P:
        brand = "IBM POWER9";
        break;
      case PVR_POWER10:
        brand = "IBM Power10";
        break;
      case PVR_POWER11:
        brand = "IBM Power11";
        break;
      default:
        brand = "PowerPC";
        break;
    }

    copy_str(cpuid_info.vendor_id.str, CPUID_VENDOR_STR_LENGTH, "IBM");
    copy_str(cpuid_info.brand_id.str,  CPUID_BRAND_STR_LENGTH,  brand);

    cpuid_info.version.raw[0] = pvr;

    // The hardware IDs of the threads of a core differ only in their low bits.
    int smt_shift = 0;
    while ((1 << smt_shift) < fdt_platform.threads_per_core) {
        smt_shift++;
    }

    cpuid_info.flags.htt             = fdt_platform.threads_per_core > 1;

    // The timebase (read by get_tsc()) is always available, so advertise a
    // TSC; this lets the random-pattern tests seed their PRSG from a live
    // counter.
    cpuid_info.flags.rdtsc           = true;

    // The device tree lists every thread of every core in the machine.
    if (fdt_platform.num_cpus > 0) {
        cpuid_info.topology.core_count      = fdt_platform.num_cpus / fdt_platform.threads_per_core;
        cpuid_info.topology.thread_count    = fdt_platform.num_cpus;
        cpuid_info.topology.thread_per_core = fdt_platform.threads_per_core;
    } else {
        cpuid_info.topology.core_count      = -1;
        cpuid_info.topology.thread_count    = -1;
    }
    cpuid_info.topology.is_hybrid    =  0;
    cpuid_info.topology.ecore_count  = -1;
    cpuid_info.topology.pcore_count  = -1;
    cpuid_info.topology.smt_shift    =  smt_shift;
}

core_type_t get_ap_hybrid_type(void)
{
    return CORE_PCORE;
}
