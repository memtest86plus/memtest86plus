// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef CONFIG_NETWORKING
#define CONFIG_NETWORKING 0
#endif

#ifndef CONFIG_NET_RX
#define CONFIG_NET_RX 0
#endif

/* Maximum accepted received Ethernet frame, including VLAN tags and FCS. */
#define NET_RX_FRAME_MAX 1024

/* Keep configuration conditionals at this public boundary. */
#if CONFIG_NETWORKING
void net_config_reset(void);
bool net_config_parse(const char *value, size_t length);
void net_config_invalid(void);
bool net_log_enabled(void);
void net_log_record(const char *record, size_t length);
void net_flush(uint32_t timeout_ms);
void net_prepare(void);
void net_reconnect(void);
uint64_t net_mmio_pde(uint64_t physical, uint64_t fallback);
uint64_t net_mmio_base(uint64_t entry);
bool net_mmio_range_present(uint64_t physical, size_t size);
#else
static inline void net_config_reset(void)
{
}
static inline bool net_config_parse(const char *v, size_t n)
{
    (void)v;
    (void)n;
    return false;
}
static inline void net_config_invalid(void)
{
}
static inline bool net_log_enabled(void)
{
    return false;
}
static inline void net_log_record(const char *r, size_t n)
{
    (void)r;
    (void)n;
}
static inline void net_flush(uint32_t ms)
{
    (void)ms;
}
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
