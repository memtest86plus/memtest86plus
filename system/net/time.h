// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_TIME_H
#define NET_TIME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef NET_HOSTED

uint64_t net_now(void);

#else

#include "../tsc.h"
#include "../cpuinfo.h"

static inline uint64_t net_now(void)
{
    return clks_per_msec ? get_tsc() / clks_per_msec : 0;
}

#endif

static inline bool net_expired(uint64_t now, uint64_t deadline)
{
    return (int64_t)(now - deadline) >= 0;
}

static inline uint64_t net_deadline(uint64_t now, uint32_t ms)
{
    return now + ms;
}

#endif
