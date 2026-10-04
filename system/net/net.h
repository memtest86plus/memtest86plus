// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef CONFIG_NETWORKING
#define CONFIG_NETWORKING 0
#endif

/* Keep configuration conditionals at this public boundary. */
#if CONFIG_NETWORKING
void net_prepare(void);
void net_reconnect(void);
uint64_t net_mmio_pde(uint64_t physical, uint64_t fallback);
uint64_t net_mmio_base(uint64_t entry);
bool net_mmio_range_present(uint64_t physical, size_t size);
#else
static inline void net_prepare(void)
{
}
static inline void net_reconnect(void)
{
}
static inline uint64_t net_mmio_pde(uint64_t p, uint64_t e)
{
    (void)p;
    return e;
}
static inline uint64_t net_mmio_base(uint64_t e)
{
    return e & UINT64_C(0x000fffffffe00000);
}
static inline bool net_mmio_range_present(uint64_t p, size_t n)
{
    (void)p;
    (void)n;
    return true;
}
#endif

#endif
