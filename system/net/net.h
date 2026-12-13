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
#ifndef CONFIG_NET_DIAGS
#define CONFIG_NET_DIAGS 0
#endif

/* Maximum controllers returned by net_info(). */
#define NET_INFO_MAX 16

/* Sentinel values for net_info_t fields. */
#define NET_MODE_UNSET 0xff
#define NET_INDEX_UNSET 0xff

/* Maximum accepted received Ethernet frame, including VLAN tags and FCS.
 * Nothing the stack consumes is close to 512 bytes; drivers may keep a
 * larger hardware DMA unit and let the shared receive path drop the rest. */
#define NET_RX_FRAME_MAX 512

/* Driver-specific diagnostic words captured after controller start. */
#define NET_DIAG_WORDS 32

typedef struct {
    /* Report-only counters, read with relaxed atomics and never used to synchronize service state. */
    uint32_t records_lost;
    uint32_t loss_ts_ds;
    uint32_t queue_depth;
    uint32_t tx_wait;
    uint32_t duplicate_ip;
    uint32_t arp_misses, tx_errors;
#if CONFIG_NET_RX
    uint32_t arp_reply_drops;
#endif
    uint32_t rx_drops, rx_other, link_drops;
#if CONFIG_NET_DIAGS
    uint32_t diag[NET_DIAG_WORDS];
#endif
    uint16_t vendor, device_id;
    /* Single-byte report-only state; readers cannot see a torn value. */
    uint8_t index;
    uint8_t bus, device, function;
    uint8_t revision, driver, state;
    uint8_t mode;
    uint8_t skip; /* net_skip_t reason (NET_SKIP_*), see net_internal.h */
    uint8_t prepare; /* net_prepare_reason_t, valid when skip is NET_SKIP_PREPARE */
    uint8_t start; /* net_start_reason_t, valid when skip is NET_SKIP_START */
    uint8_t mmio; /* net_mmio_reason_t recorded for a start failure */
    uint8_t arp_retries;
    bool link_up;
    bool neighbor_valid;
    bool loss_ts_valid;
    bool drain_incomplete;
} net_info_t;

typedef struct {
    uint32_t time_ms;
    uint32_t seq; /* orders a pending link-up/down pair; not a timestamp */
    uint16_t vendor, device_id;
    uint8_t index;
    uint8_t bus, device, function;
    uint8_t driver;
    bool up;
} net_link_event_t;

typedef void (*net_link_event_handler_t)(const net_link_event_t *event);

/* Keep configuration conditionals at this public boundary. */
#if CONFIG_NETWORKING
void net_config_reset(void);
bool net_config_parse(const char *value, size_t length);
void net_config_invalid(void);
bool net_log_enabled(void);
void net_log_record(const char *record, size_t length);
uint32_t net_flush(uint32_t timeout_ms);
void net_screen_dirty(int first_row, int first_col, int last_row, int last_col);
void net_init(void);
bool net_reinit(int cpu);
void net_show_status(void);
size_t net_info(net_info_t *out, size_t capacity);
bool net_info_at(size_t slot, net_info_t *out);
void net_diag_refresh(void);
const char *net_driver_name(uint8_t driver);
void net_poll(int cpu);
void net_set_owner(int cpu);
#ifdef NET_HOSTED
void net_set_link_event_handler(net_link_event_handler_t handler);
#endif
void net_link_event_flush(void);
bool net_suspend(void);
void net_resume(int cpu);
bool net_shutdown(void);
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
static inline uint32_t net_flush(uint32_t ms)
{
    (void)ms;
    return 0;
}
static inline void net_screen_dirty(int a, int b, int c, int d)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
}
static inline void net_init(void)
{
}
static inline bool net_reinit(int cpu)
{
    (void)cpu;
    return false;
}
static inline void net_show_status(void)
{
}
static inline size_t net_info(net_info_t *out, size_t capacity)
{
    (void)out;
    (void)capacity;
    return 0;
}
static inline bool net_info_at(size_t slot, net_info_t *out)
{
    (void)slot;
    (void)out;
    return false;
}
static inline void net_diag_refresh(void)
{
}
static inline const char *net_driver_name(uint8_t driver)
{
    (void)driver;
    return "none";
}
static inline void net_poll(int cpu)
{
    (void)cpu;
}
static inline void net_set_owner(int cpu)
{
    (void)cpu;
}
static inline void net_set_link_event_handler(net_link_event_handler_t handler)
{
    (void)handler;
}
static inline void net_link_event_flush(void)
{
}
static inline bool net_suspend(void)
{
    return true;
}
static inline void net_resume(int cpu)
{
    (void)cpu;
}
static inline bool net_shutdown(void)
{
    return true;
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
