// SPDX-License-Identifier: GPL-2.0-only

#include "net.h"
#include "pci.h"
#include "core.h"
#include "ethernet.h"
#include "ipxe/ipxe_compat.h"
#include "drivers/memtest_common.h"
#include "drivers/intel/intel_memtest.h"
#include "drivers/realtek/realtek_memtest.h"
#include "drivers/skge/skge_memtest.h"
#include "drivers/sky2/sky2_memtest.h"
#include "drivers/tg3/tg3_memtest.h"
#include "drivers/bnxt/bnxt_memtest.h"
#include "drivers/intelx/intelx_memtest.h"
#include "drivers/marvell/marvell_memtest.h"

/* Fixed-width strings avoid relocations in the relocated image. */
static const char driver_names[][8] = {
    [NET_DRIVER_NONE] = "none",
    [NET_DRIVER_INTEL] = "intel",
    [NET_DRIVER_REALTEK] = "realtek",
    [NET_DRIVER_SKGE] = "skge",
    [NET_DRIVER_SKY2] = "sky2",
    [NET_DRIVER_TG3] = "tg3",
    [NET_DRIVER_BNXT] = "bnxt",
    [NET_DRIVER_INTELX] = "intelx",
    [NET_DRIVER_MARVELL] = "marvell",
};

_Static_assert(sizeof(driver_names) / sizeof(driver_names[0]) == NET_DRIVER_MARVELL + 1, "driver name table covers net_driver_t");

const char *net_driver_name(uint8_t driver)
{
    if (driver > NET_DRIVER_MARVELL) {
        return "?";
    }
    return driver_names[driver];
}

#define NET_DRIVER_MATCH(cfg, prefix) \
    if (prefix##_memtest_match(vendor, device)) { return NET_DRIVER_##cfg; }

net_driver_t net_driver_match(uint16_t vendor, uint16_t device)
{
    NET_DRIVER_LIST(NET_DRIVER_MATCH)
    (void)vendor;
    (void)device;
    return NET_DRIVER_NONE;
}

#define NET_DRIVER_MEMORY(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        return prefix##_memtest_memory_size();

size_t net_driver_memory(net_driver_t driver)
{
    switch (driver) {
    NET_DRIVER_LIST(NET_DRIVER_MEMORY)
    default:
        return 0;
    }
}

#define NET_DRIVER_BUDGET(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        return cfg##_MEMORY_BUDGET;

size_t net_driver_budget(net_driver_t driver)
{
    switch (driver) {
    NET_DRIVER_LIST(NET_DRIVER_BUDGET)
    default:
        return 0;
    }
}

/* Enter the driver's compatibility context and return its active state. */
static inline __attribute__((always_inline))
netdrv_memtest_state_t *driver_state(net_interface_t *n)
{
    ipxe_compat_enter(n);
    netdrv_memtest_state_t *s = netdrv_memtest_state(n);
    return s && s->active && s->netdev ? s : NULL;
}

#define NET_DRIVER_START(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        ok = prefix##_memtest_start(n); \
        break;

/* A failed compatibility pool means no RX/TX buffers; do not report the
 * interface up when its driver could not allocate any. */
bool net_driver_start(net_interface_t *n, net_start_reason_t *reason)
{
    *reason = NET_START_NONE;
    ipxe_compat_enter(n);
    bool ok = false;
    switch (n->resources.controller.driver) {
    NET_DRIVER_LIST(NET_DRIVER_START)
    default:
        break;
    }
    if (!ok) {
        *reason = NET_START_DRIVER;
        return false;
    }
    /* The driver owns hardware from here, even if a later check fails. */
    n->started = true;
    if (ipxe_compat_pool_failed()) {
        *reason = NET_START_POOL;
        return false;
    }
    /* Only drivers that fill n->mac before returning from start pass. */
    if (!net_mac_is_unicast(n->mac)) {
        *reason = NET_START_MAC;
        return false;
    }
    return true;
}

#define NET_DRIVER_TRANSMIT(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        return prefix##_memtest_transmit(s, frame, length);

bool net_driver_transmit(net_interface_t *n, const void *frame, size_t length)
{
    if (n->stopping) {
        return false;
    }
    netdrv_memtest_state_t *s = driver_state(n);
    if (!s) {
        return false;
    }
    switch (n->resources.controller.driver) {
    NET_DRIVER_LIST(NET_DRIVER_TRANSMIT)
    default:
        break;
    }
    (void)n;
    (void)frame;
    (void)length;
    return false;
}

#define NET_DRIVER_POLL(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        prefix##_memtest_poll(s); \
        return !s->failed;

bool net_driver_poll(net_interface_t *n)
{
    if (n->stopping) {
        return true;
    }
    netdrv_memtest_state_t *s = driver_state(n);
    if (!s) {
        return true;
    }
    if (s->failed) {
        return false;
    }
    switch (n->resources.controller.driver) {
    NET_DRIVER_LIST(NET_DRIVER_POLL)
    default:
        break;
    }
    return true;
}

#define NET_DRIVER_STOP(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        return !prefix##_memtest_stop(s);

#define NET_DRIVER_DIAG(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        prefix##_memtest_diag(n, s); \
        break;

#if CONFIG_NET_DIAGS
void net_driver_diag(net_interface_t *n)
{
    if (!n->started || net_interface_state(n) != NET_RUNNING || n->stopping) {
        return;
    }
    netdrv_memtest_state_t *s = driver_state(n);
    if (!s) {
        return;
    }
    switch (n->resources.controller.driver) {
    NET_DRIVER_DIAG_LIST(NET_DRIVER_DIAG)
    default:
        break;
    }
}
#endif

bool net_driver_stop_failed(net_interface_t *n)
{
    ipxe_compat_enter(n);
    netdrv_memtest_state_t *s = netdrv_memtest_state(n);
    if (!s || !s->active) {
        return false;
    }
    switch (n->resources.controller.driver) {
    NET_DRIVER_LIST(NET_DRIVER_STOP)
    default:
        break;
    }
    (void)n;
    /* No driver matched: nothing was opened, so nothing failed to close. */
    return false;
}

#define NET_DRIVER_PENDING(cfg, prefix) \
    case NET_DRIVER_##cfg: \
        return prefix##_memtest_pending(s);

bool net_driver_pending(net_interface_t *n)
{
    if (n->stopping) {
        return false;
    }
    netdrv_memtest_state_t *s = driver_state(n);
    if (!s) {
        return false;
    }
    switch (n->resources.controller.driver) {
    NET_DRIVER_LIST(NET_DRIVER_PENDING)
    default:
        break;
    }
    (void)n;
    return false;
}
