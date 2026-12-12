// SPDX-License-Identifier: GPL-2.0-only

#include "net.h"
#include "net_internal.h"
#include "config.h"
#include "pci.h"
#include "memory.h"
#include "dma.h"
#include "ipxe/ipxe_compat.h"
#include "arp.h"
#include "udp.h"
#include "../../lib/string.h"
#include "../heap.h"
#include "../pmem.h"
#include "boot.h"
#include "../memsize.h"
#include "../screen.h"
#ifndef NET_HOSTED
#include "mmio.h"
#include "time.h"
#include "../../lib/unistd.h"
#endif

#define NET_STATUS_IOMMU_ROW 10
#define NET_STATUS_ERROR_ROW 11
#define NET_STATUS_ROW_START 12
#define NET_STATUS_LIST_ROWS 10

_Static_assert(NET_MAX_TARGETS + 1 <= NET_STATUS_LIST_ROWS, "status list covers configured targets");
_Static_assert(NET_STATUS_ROW_START + NET_STATUS_LIST_ROWS <= SCREEN_HEIGHT,
               "status list and target rows fit on screen");
_Static_assert(NET_STATUS_ERROR_ROW < NET_STATUS_ROW_START &&
               NET_STATUS_IOMMU_ROW < NET_STATUS_ERROR_ROW, "status header rows stay distinct");

#define NET_RUNTIME_GUARD_MAGIC UINT64_C(0x4e45544755524421)
#define NET_ARENA_GUARD_WORDS 4
#define NET_ARENA_GUARD_SIZE (NET_ARENA_GUARD_WORDS * sizeof(uint32_t))
#define NET_ARENA_GUARD_MAGIC 0x4e415244u

static net_pci_prepare_t prepared[NET_MAX_TARGETS];
static bool ready[NET_MAX_TARGETS];
static net_identity_t resolved[NET_MAX_TARGETS];
static bool resolved_valid[NET_MAX_TARGETS];
static net_iommu_t iommu_desc;

static const net_identity_t *target_identity(const net_config_t *cfg, unsigned target)
{
    return resolved_valid[target] ? &resolved[target] : &cfg->targets[target].id;
}

#ifndef NET_HOSTED
static const char *iommu_status;

/* Clear one unit's translation enable bit. Returns 0 on failure. */
/* IOMMU remapping-unit registers and translation-enable bits. */
#define DMAR_GCMD   0x18
#define DMAR_GSTS   0x1c
#define DMAR_TE     UINT32_C(0x80000000)
#define IVRS_CTRL   0x18
#define IVRS_STATUS 0x20
#define IVRS_EN     UINT64_C(1)

static int iommu_unit_disable(net_iommu_kind_t kind, uint64_t base, bool *active)
{
    net_bar_t bar = {.base = base, .size = PAGE_SIZE, .index = 0, .prefetch = false};
    uintptr_t cpu = net_mmio_map(&bar, 0, PAGE_SIZE);
    if (!cpu) {
        return 0;
    }
    uint64_t deadline = net_deadline(net_now(), NET_IOMMU_DISABLE_MS);
    if (kind == NET_IOMMU_INTEL) {
        volatile uint32_t *gcmd = (volatile uint32_t *)(cpu + DMAR_GCMD);
        volatile uint32_t *gsts = (volatile uint32_t *)(cpu + DMAR_GSTS);
        uint32_t cmd = *gcmd;
        if (!(cmd & DMAR_TE)) {
            return 1;
        }
        *active = true;
        *gcmd = cmd & ~DMAR_TE;
        for (unsigned spin = 0; (*gsts & DMAR_TE) && spin < 100000; spin++) {
            if (net_expired(net_now(), deadline)) {
                break;
            }
            usleep(NET_POLL_INTERVAL_US);
        }
        return !(*gsts & DMAR_TE);
    }
    else if (kind == NET_IOMMU_AMD) {
        volatile uint64_t *ctrl = (volatile uint64_t *)(cpu + IVRS_CTRL);
        volatile uint64_t *status = (volatile uint64_t *)(cpu + IVRS_STATUS);
        uint64_t value = *ctrl;
        if (!(value & IVRS_EN)) {
            return 1;
        }
        *active = true;
        *ctrl = value & ~IVRS_EN;
        for (unsigned spin = 0; (*status & IVRS_EN) && spin < 100000; spin++) {
            if (net_expired(net_now(), deadline)) {
                break;
            }
            usleep(NET_POLL_INTERVAL_US);
        }
        return !(*status & IVRS_EN);
    }
    return 1;
}

/* Bypass VT-d/AMD-Vi for the duration of memtest. */
static bool iommu_apply(const net_iommu_t *desc)
{
    if (!desc->valid || !desc->unit_count || desc->kind == NET_IOMMU_NONE) {
        return true;
    }
    bool active = false;
    for (unsigned i = 0; i < desc->unit_count; i++) {
        if (!iommu_unit_disable(desc->kind, desc->units[i], &active)) {
            iommu_status = "IOMMU translation active; netconsole disabled";
            return false;
        }
    }
    if (active) {
        iommu_status = "IOMMU translation disabled for this run";
    }
    return true;
}
#endif

static net_controller_t controller_cache[NET_MAX_CONTROLLERS];
static size_t controller_count;
static bool controller_cached;

/* PCIe hotplug is not supported: the boot-time resource and MMIO model cannot absorb a device appearing after net_prepare().
 * Discover once and reuse the result for report snapshots. */
static const net_controller_t *net_controllers(size_t *count)
{
    if (!controller_cached) {
        controller_count = net_pci_discover(controller_cache, NET_MAX_CONTROLLERS);
        controller_cached = true;
    }
    *count = controller_count;
    return controller_cache;
}

void net_prepare(void)
{
    const net_config_t *cfg = net_config_get();
    bool iommu_parsed = net_dma_platform_safe(&iommu_desc);
#ifndef NET_HOSTED
    if (!iommu_parsed) {
        iommu_status = "IOMMU table parse failed";
    }
#endif
    if (!cfg->count || !iommu_parsed) {
        return;
    }
    /* Descriptor verified; identity or translated IOVA applies. */
    net_controller_t controllers[NET_MAX_CONTROLLERS];
    size_t count = net_pci_discover(controllers, NET_MAX_CONTROLLERS);
    uint32_t claimed = 0;
    int8_t selected[NET_MAX_TARGETS];
    for (unsigned target = 0; target < NET_MAX_TARGETS; target++) {
        selected[target] = -1;
        resolved_valid[target] = false;
    }

    /* Resolve exact and device selectors, regardless of configuration order. */
    for (unsigned target = 0; target < cfg->count; target++) {
        const net_target_t *t = &cfg->targets[target];
        if (t->select == NET_SELECT_DEVICE) {
            size_t i = net_pci_select_device(controllers, count, t->select_device, t->select_function, claimed);
            if (i == count) {
                continue;
            }
            selected[target] = (int8_t)i;
            resolved[target] = controllers[i].id;
            resolved_valid[target] = true;
            claimed |= UINT32_C(1) << i;
            continue;
        }
        for (unsigned i = 0; i < count; i++) {
            net_controller_t *c = &controllers[i];
            if (c->driver == NET_DRIVER_NONE || (claimed & (UINT32_C(1) << i))) {
                continue;
            }
            if (c->id.bus != t->id.bus || c->id.device != t->id.device || c->id.function != t->id.function) {
                continue;
            }
            selected[target] = (int8_t)i;
            resolved[target] = c->id;
            resolved_valid[target] = true;
            claimed |= UINT32_C(1) << i;
            break;
        }
    }

    bool changed = false;
    for (unsigned target = 0; target < cfg->count; target++) {
        if (selected[target] < 0) {
            continue;
        }
        net_controller_t *c = &controllers[selected[target]];
        if (!net_pci_prepare(c, &prepared[target])) {
            continue;
        }
        uint64_t bases[NET_PCI_BAR_COUNT], sizes[NET_PCI_BAR_COUNT];
        unsigned ranges = 0;
        bool valid = true;
        uint64_t image = (uintptr_t)_start, image_end = (uintptr_t)_end;
        for (unsigned j = 0; j < prepared[target].resources.bar_count; j++) {
            const net_bar_t *bar = &prepared[target].resources.bars[j];
            /* Compare sizes rather than bar->base + bar->size, which can
             * wrap when the aperture ends at the top of the address space. */
            if (bar->base < image_end &&
                (bar->base >= image || bar->size > image - bar->base)) {
                valid = false;
                break;
            }
            /* bar_count is bounded by NET_PCI_BAR_COUNT, but keep the
             * fill explicitly bounded against a malformed resource set. */
            if (ranges == NET_PCI_BAR_COUNT) {
                valid = false;
                break;
            }
            bases[ranges] = bar->base;
            sizes[ranges] = bar->size;
            ranges++;
        }
        /* The helper rolls back every range if one of them fails. */
        if (!valid || !net_memory_exclude_ranges(bases, sizes, ranges)) {
            net_pci_restore(&prepared[target]);
        } else {
            ready[target] = true;
            changed = true;
        }
    }
    if (changed) {
#ifndef NET_HOSTED
        /* Roll back every unit if one reservation fails. */
        uint64_t iommu_bases[NET_IOMMU_MAX_UNITS], iommu_sizes[NET_IOMMU_MAX_UNITS];
        for (unsigned i = 0; i < iommu_desc.unit_count; i++) {
            iommu_bases[i] = iommu_desc.units[i];
            iommu_sizes[i] = PAGE_SIZE;
        }
        bool iommu_excluded = net_memory_exclude_ranges(iommu_bases, iommu_sizes,
                                                        iommu_desc.unit_count);
#endif
        heap_init(); /* Before SMP/USB, so no cached allocation is invalidated. */
#ifndef NET_HOSTED
        bool iommu_ok = iommu_excluded;
        if (!iommu_excluded) {
            iommu_status = "IOMMU page reservation failed";
        } else if (!iommu_apply(&iommu_desc)) {
            /* iommu_apply() normally records the unit-specific reason;
             * keep a status even if a future path returns without one. */
            if (!iommu_status) {
                iommu_status = "IOMMU translation disable failed";
            }
            /* Translation could not be disabled; return the pages rather than
             * leaving the reservations in place for a target that will not run. */
            net_memory_restore();
            iommu_ok = false;
        }
        if (!iommu_ok) {
            for (unsigned target = 0; target < cfg->count; target++) {
                if (ready[target]) {
                    net_pci_restore(&prepared[target]);
                }
                ready[target] = false;
            }
        }
#endif
    }
}

bool net_log_enabled(void)
{
    const net_config_t *cfg = net_config_get();
    for (unsigned i = 0; i < cfg->count; i++) {
        if (cfg->targets[i].mode == NET_MODE_LOG) {
            return true;
        }
    }
    return false;
}
#include "core.h"
#include "netconsole.h"
#include "console.h"
#include "time.h"
#include "../../lib/unistd.h"
#include "../../lib/print.h"

#ifndef NET_HOSTED
bool net_interface_tx_gated(const net_interface_t *interface, uint64_t now)
{
    if (!interface->link_up || net_link_settling(interface, now)) {
        return true;
    }
    return net_send_blocked(interface, now);
}
#endif

/* This arena owns numeric references and per-interface compatibility state. */
typedef struct {
    uintptr_t interfaces[NET_MAX_TARGETS];
    uint64_t compat_guard_before;
    struct ipxe_compat_context compat[NET_MAX_TARGETS];
    uint64_t compat_guard_after;
    volatile bool servicing;
    bool suspended;
    bool guard_failed;
    bool guard_reported;
    int owner;
    uint8_t count;
} net_runtime_t;
static net_arena_t runtime_arena;
static net_runtime_t *runtime(void)
{
    return runtime_arena.cpu ? (net_runtime_t *)runtime_arena.cpu : NULL;
}

static uint32_t *net_guard_words(const net_interface_t *n)
{
    return (uint32_t *)(n->arena.cpu + n->guard_offset);
}

static void net_guard_write(net_interface_t *n)
{
    if (!n || !n->guard_size) {
        return;
    }
    uint32_t *words = net_guard_words(n);
    for (unsigned i = 0; i < NET_ARENA_GUARD_WORDS; i++) {
        words[i] = NET_ARENA_GUARD_MAGIC;
    }
}

static bool net_guard_ok(const net_interface_t *n)
{
    if (!n || !n->guard_size) {
        return true;
    }
    const uint32_t *words = net_guard_words(n);
    for (unsigned i = 0; i < NET_ARENA_GUARD_WORDS; i++) {
        if (words[i] != NET_ARENA_GUARD_MAGIC) {
            return false;
        }
    }
    return true;
}

static void net_guard_fail(net_runtime_t *r, const char *where)
{
    (void)where;
    if (!r) {
        return;
    }
    __atomic_store_n(&r->guard_failed, true, __ATOMIC_RELEASE);
    if (!__atomic_exchange_n(&r->guard_reported, true, __ATOMIC_ACQ_REL)) {
#ifndef NET_HOSTED
        printf(11, 0, "netconsole: %s guard failure", where);
#endif
    }
}

static bool net_runtime_guard_ok(net_runtime_t *r)
{
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        return false;
    }
    if (r->compat_guard_before != NET_RUNTIME_GUARD_MAGIC ||
        r->compat_guard_after != NET_RUNTIME_GUARD_MAGIC ||
        ipxe_compat_faulted()) {
        net_guard_fail(r, "runtime context");
        return false;
    }
    return true;
}

typedef enum {
    NET_MATCH_ANY = 0,
    NET_MATCH_RUNNING = 1,
} net_match_t;

static net_interface_t *net_find_interface(net_runtime_t *r, const net_identity_t *id, net_match_t match)
{
    if (!r) {
        return NULL;
    }
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (match == NET_MATCH_RUNNING && n->state != NET_RUNNING) {
            continue;
        }
        if (n->target.id.bus == id->bus && n->target.id.device == id->device &&
            n->target.id.function == id->function) {
            return n;
        }
    }
    return NULL;
}

void net_log_link_event(const net_link_event_t *event) __attribute__((weak));
#ifdef NET_HOSTED
static net_link_event_handler_t link_event_handler = net_log_link_event;
#endif

static bool link_event_lock(net_interface_t *n)
{
    bool expected = false;
    return __atomic_compare_exchange_n(&n->link_event_lock, &expected, true, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void link_event_unlock(net_interface_t *n)
{
    __atomic_store_n(&n->link_event_lock, false, __ATOMIC_RELEASE);
}

static bool link_event_acquire(net_interface_t *n)
{
    for (unsigned spin = 0; spin < NET_LINK_LOCK_SPINS; spin++) {
        if (link_event_lock(n)) {
            return true;
        }
    }
    return false;
}

static void link_event_reset(net_interface_t *n)
{
    if (!link_event_acquire(n)) {
        return;
    }
    n->link_up = false;
    n->gratuitous_arp_pending = false;
    n->gratuitous_arp_deadline = 0;
    n->link_up_pending = false;
    n->link_down_pending = false;
    n->link_up_time_set = false;
    n->link_down_time_set = false;
    n->link_up_time_ms = 0;
    n->link_down_time_ms = 0;
    n->link_settle_deadline = 0;
    n->link_up_seq = 0;
    n->link_down_seq = 0;
    n->link_event_seq = 0;
    link_event_unlock(n);
}

/* A command-line MAC removes ARP from the target's path.  Keep it across
 * link flaps and reinitialisation, where the normal neighbour cache is
 * invalidated. */
static void static_neighbor_apply(net_interface_t *n)
{
    if (n->target.neighbor_static) {
        memcpy(n->neighbor, n->target.neighbor_mac, MAC_ADDR_LEN);
        n->neighbor_valid = true;
        n->neighbor_expires = UINT64_MAX;
        n->neighbor_max = UINT64_MAX;
        n->arp_retries = 0;
        n->arp_deadline = 0;
    }
}

void net_link_event_changed(net_interface_t *n, bool up)
{
    if (!n) {
        return;
    }
    bool locked = false;
    for (unsigned attempt = 0; attempt < 2 && !locked; attempt++) {
        locked = link_event_acquire(n);
    }
    if (!locked) {
        n->state = NET_FAILED;
        return;
    }
    if (n->link_up == up) {
        link_event_unlock(n);
        return;
    }
    n->link_up = up;
    if (up) {
        if (!n->target.neighbor_static) {
            n->gratuitous_arp_pending = true;
            n->gratuitous_arp_deadline = 0;
        }
        net_link_up_reset(n);
        n->link_settle_deadline = net_deadline(net_now(), NET_LINK_SETTLE_MS);
        n->link_up_pending = true;
        n->link_up_time_set = false;
        n->link_up_seq = ++n->link_event_seq;
    } else {
        n->gratuitous_arp_pending = false;
        n->gratuitous_arp_deadline = 0;
        n->link_settle_deadline = 0;
        /* The next segment may have a different router. */
        if (!n->target.neighbor_static) {
            n->neighbor_valid = false;
            n->neighbor_expires = 0;
            n->neighbor_max = 0;
        }
        n->link_down_pending = true;
        n->link_down_time_set = false;
        n->link_down_seq = ++n->link_event_seq;
    }
    link_event_unlock(n);
}

void net_link_event_poll(net_interface_t *n, uint64_t now)
{
    if (!n) {
        return;
    }
    uint32_t stamp = (uint32_t)now;
    if (!link_event_acquire(n)) {
        return;
    }
    if (n->link_up_pending && !n->link_up_time_set) {
        n->link_up_time_ms = stamp;
        n->link_up_time_set = true;
    }
    if (n->link_down_pending && !n->link_down_time_set) {
        n->link_down_time_ms = stamp;
        n->link_down_time_set = true;
    }
    link_event_unlock(n);
}

static void link_event_fill(net_link_event_t *event, net_interface_t *n, bool up,
                            uint32_t time_ms, uint32_t seq)
{
    const net_identity_t *id = &n->resources.controller.id;
    *event = (net_link_event_t){
        .index = n->index,
        .bus = id->bus,
        .device = id->device,
        .function = id->function,
        .vendor = n->resources.controller.vendor,
        .device_id = n->resources.controller.device,
        .driver = n->resources.controller.driver,
        .up = up,
        .time_ms = time_ms,
        .seq = seq,
    };
}

#ifdef NET_HOSTED
void net_set_link_event_handler(net_link_event_handler_t handler)
{
    link_event_handler = handler;
}
#endif

void net_link_event_flush(void)
{
#ifdef NET_HOSTED
    net_link_event_handler_t handler = link_event_handler;
#else
    net_link_event_handler_t handler = net_log_link_event;
#endif
    if (!handler) {
        return;
    }
    net_runtime_t *r = runtime();
    if (!r) {
        return;
    }
    uint32_t now = (uint32_t)net_now();
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        net_link_event_t events[2];
        unsigned count = 0;
        if (!link_event_acquire(n)) {
            continue;
        }
        if (n->link_up_pending) {
            uint32_t time_ms = n->link_up_time_set ? n->link_up_time_ms : now;
            link_event_fill(&events[count++], n, true, time_ms, n->link_up_seq);
            n->link_up_pending = false;
            n->link_up_time_set = false;
        }
        if (n->link_down_pending) {
            uint32_t time_ms = n->link_down_time_set ? n->link_down_time_ms : now;
            link_event_fill(&events[count++], n, false, time_ms, n->link_down_seq);
            n->link_down_pending = false;
            n->link_down_time_set = false;
        }
        link_event_unlock(n);
        if (count == 2 && events[0].seq > events[1].seq) {
            net_link_event_t swap = events[0];
            events[0] = events[1];
            events[1] = swap;
        }
        for (unsigned j = 0; j < count; j++) {
            handler(&events[j]);
        }
    }
}

static void net_stop_started(net_interface_t *n)
{
    if (n->started) {
        if (net_driver_stop(n)) {
            n->state = NET_FAILED;
        } else {
            net_driver_quarantine(n);
        }
        n->started = false;
    }
}

static bool net_queue_reset(net_interface_t *n)
{
    if (n->target.mode != NET_MODE_LOG) {
        return true;
    }
    if (!n->queue_offset) {
        return false;
    }
    net_queue_t *queue = net_arena_cpu(&n->arena, n->queue_offset, sizeof(net_queue_t));
    if (!queue) {
        return false;
    }
    queue->head = 0;
    queue->tail = 0;
    queue->corrupt = false;
    for (unsigned slot = 0; slot < NET_QUEUE_RECORDS; slot++) {
        queue->sequence[slot] = slot;
    }
    return true;
}

/* Reset every per-run field of an interface while keeping the persistent target, resources, arena and queue placement intact. */
static bool net_interface_reset_state(net_interface_t *n)
{
    n->driver_offset = 0;
    n->mmio = 0;
    n->state = NET_PREPARED;
    n->started = false;
    n->tx_busy = false;
    __atomic_store_n(&n->drain_incomplete, false, __ATOMIC_RELAXED);
    net_guard_write(n);
    n->link_up = false;
    link_event_reset(n);
    n->neighbor_valid = false;
    n->arp_retries = 0;
    n->arp_deadline = 0;
#if CONFIG_NET_RX
    n->arp_reply_deadline = 0;
    n->rx_poll_deadline = 0;
#endif
    net_tx_deadline_store(n, 0);
    n->neighbor_expires = 0;
    n->neighbor_max = 0;
    n->loss_deadline = 0;
    n->redraw_deadline = 0;
    n->ip_id = 0;
    n->records_lost = 0;
    n->loss_reported = 0;
    n->loss_lock = false;
    n->loss_ts_valid = false;
    n->loss_ts_ds = 0;
    n->duplicate_ip = 0;
    n->arp_misses = 0;
#if CONFIG_NET_RX
    n->arp_reply_drops = 0;
#endif
    n->tx_errors = 0;
    n->rx_drops = 0;
    n->rx_other = 0;
    n->link_drops = 0;
    n->dirty_row = 0;
    memset(n->dirty, 0, sizeof(n->dirty));
    memset(n->neighbor, 0, sizeof(n->neighbor));
    static_neighbor_apply(n);
    net_diag_clear(n);
    return net_queue_reset(n);
}

static bool net_interface_start(net_runtime_t *r, net_interface_t *n)
{
    if (net_driver_start(n)) {
        if (!net_guard_ok(n)) {
            net_guard_fail(r, "interface arena");
            n->state = NET_FAILED;
            return false;
        }
        n->state = NET_RUNNING;
        net_link_event_poll(n, net_now());
        net_driver_diag(n);
        return true;
    }
    net_stop_started(n);
    if (n->state != NET_QUARANTINED) {
        n->state = NET_FAILED;
    }
    link_event_reset(n);
    return false;
}

void net_init(void)
{
    const net_config_t *cfg = net_config_get();
    bool any = false;
    for (unsigned i = 0; i < cfg->count; i++) {
        any = any || ready[i];
    }
    if (!any || !net_arena_create(&runtime_arena, sizeof(net_runtime_t), NET_ARENA_ALIGN)) {
        return;
    }
    net_runtime_t *r = runtime();
    r->compat_guard_before = NET_RUNTIME_GUARD_MAGIC;
    r->compat_guard_after = NET_RUNTIME_GUARD_MAGIC;
    __atomic_store_n(&r->guard_failed, false, __ATOMIC_RELAXED);
    __atomic_store_n(&r->guard_reported, false, __ATOMIC_RELAXED);
    ipxe_compat_bind_contexts(r->compat, NET_MAX_TARGETS);
    for (unsigned i = 0; i < cfg->count; i++) {
        if (!ready[i]) {
            continue;
        }
        net_driver_t driver = prepared[i].resources.controller.driver;
        size_t required = sizeof(net_interface_t) + sizeof(net_udp_frame_t) + net_driver_memory(driver);
        if (cfg->targets[i].mode == NET_MODE_LOG) {
            required += sizeof(net_queue_t);
        }
        size_t bytes = (required + NET_ARENA_ALIGN - 1) & ~(NET_ARENA_ALIGN - 1);
        if (bytes - required < NET_ARENA_GUARD_SIZE) {
            bytes += NET_ARENA_ALIGN;
        }
        size_t budget = net_driver_budget(driver);
        if (!budget || bytes > budget) {
            continue;
        }
        net_arena_t arena;
        if (!net_arena_create(&arena, bytes, NET_ARENA_ALIGN) || arena.size < NET_ARENA_GUARD_SIZE) {
            continue;
        }
        arena.size -= NET_ARENA_GUARD_SIZE;
        uint32_t guard_offset = arena.size;
        uint32_t offset;
        net_interface_t *n = net_arena_take(&arena, sizeof(net_interface_t), 16, &offset);
        if (!n) {
            continue;
        }
        n->arena = arena;
        n->guard_offset = guard_offset;
        n->guard_size = NET_ARENA_GUARD_SIZE;
        n->target = cfg->targets[i];
        n->target.id = *target_identity(cfg, i);
        n->resources = prepared[i].resources;
        n->index = r->count;
        if (n->target.mode == NET_MODE_LOG && !net_arena_take(&n->arena, sizeof(net_queue_t), 16, &n->queue_offset)) {
            n->state = NET_FAILED;
            continue;
        }
        if (!net_arena_take(&n->arena, sizeof(net_udp_frame_t), 16, &n->frame_offset)) {
            n->state = NET_FAILED;
            continue;
        }
        n->driver_base = n->arena.used;
        if (!net_interface_reset_state(n)) {
            n->state = NET_FAILED;
            continue;
        }
        r->interfaces[r->count++] = (uintptr_t)n;
        if (!net_interface_start(r, n)) {
            continue;
        }
        /* Every reservation remains excluded, including failed/quarantined hardware. */
    }
}

void net_show_status(void)
{
    const net_config_t *cfg = net_config_get();
    if (cfg->errors) {
        printf(NET_STATUS_ERROR_ROW, 0, "netconsole: %i invalid parameter(s)", cfg->errors);
    }
#ifndef NET_HOSTED
    if (iommu_status) {
        printf(NET_STATUS_IOMMU_ROW, 0, "netconsole: %s", iommu_status);
    }
#endif
    unsigned list_rows = 0;
    if (cfg->list) {
        net_controller_t controllers[NET_MAX_CONTROLLERS];
        size_t count = net_pci_discover(controllers, NET_MAX_CONTROLLERS);
        size_t supported = 0;
        for (unsigned i = 0; i < count; i++) {
            if (controllers[i].driver != NET_DRIVER_NONE) {
                supported++;
            }
        }
        unsigned rows_used = 0;
        if (!count) {
            prints(NET_STATUS_ROW_START, 0, "netconsole: no Ethernet controllers found");
            rows_used = 1;
        } else if (!supported) {
            prints(NET_STATUS_ROW_START, 0, "netconsole: no controllers supported by selected drivers");
            rows_used = 1;
        }
        unsigned available = NET_STATUS_LIST_ROWS - rows_used;
        unsigned limit = count < available ? (unsigned)count : available;
        if (cfg->count && limit > (unsigned)(available - cfg->count)) {
            limit = (unsigned)(available - cfg->count);
        }
        bool truncated = count > limit;
        for (unsigned i = 0; i < limit; i++) {
            net_controller_t *c = &controllers[i];
            const char *suffix = truncated && i + 1 == limit ? " ..." : "";
            printf(NET_STATUS_ROW_START + rows_used + i, 0,
                   "pci:0000:%02x:%02x.%x id=%04x:%04x rev=%02x driver=%s%s",
                   (uintptr_t)c->id.bus, (uintptr_t)c->id.device,
                   (uintptr_t)c->id.function, (uintptr_t)c->vendor,
                   (uintptr_t)c->device, (uintptr_t)c->revision,
                   net_driver_name(c->driver), suffix);
        }
        list_rows = rows_used + limit;
    }
    unsigned status_row = NET_STATUS_ROW_START + list_rows;
    net_runtime_t *r = runtime();
    for (unsigned i = 0; i < cfg->count; i++) {
        const net_identity_t *id = target_identity(cfg, i);
        net_interface_t *target = net_find_interface(r, id, NET_MATCH_RUNNING);
        bool running = target != NULL;
        if (cfg->targets[i].select == NET_SELECT_DEVICE) {
            if (!resolved_valid[i]) {
                printf(status_row + i, 0, "netconsole: pci:d%uf%u unavailable",
                       (uintptr_t)cfg->targets[i].select_device,
                       (uintptr_t)cfg->targets[i].select_function);
            } else {
                printf(status_row + i, 0, "netconsole: pci:d%uf%u -> 0000:%02x:%02x.%x %s",
                       (uintptr_t)cfg->targets[i].select_device,
                       (uintptr_t)cfg->targets[i].select_function,
                       id->bus, id->device, id->function,
                       running ? "running" : "unavailable");
            }
        } else if (!running) {
            printf(status_row + i, 0, "netconsole: pci:0000:%02x:%02x.%x unavailable", id->bus,
                   id->device, id->function);
        }
    }
}

static void net_info_fill(const net_controller_t *controller, net_info_t *out)
{
    net_runtime_t *r = runtime();
    uint8_t state = NET_UNUSED;
    uint8_t index = 0xff;
    bool link_up = false;
    const net_interface_t *diag_source = net_find_interface(r, &controller->id, NET_MATCH_ANY);
    if (diag_source) {
        state = diag_source->state;
        index = diag_source->index;
        link_up = diag_source->link_up;
    }
    *out = (net_info_t){
        .index = index,
        .bus = controller->id.bus,
        .device = controller->id.device,
        .function = controller->id.function,
        .vendor = controller->vendor,
        .device_id = controller->device,
        .revision = controller->revision,
        .driver = controller->driver,
        .state = state,
        .link_up = link_up,
    };
    net_diag_copy(out, diag_source);
}

bool net_info_at(size_t slot, net_info_t *out)
{
    if (!out || slot >= NET_INFO_MAX) {
        return false;
    }
    size_t count;
    const net_controller_t *controllers = net_controllers(&count);
    if (slot >= count) {
        return false;
    }
    net_info_fill(&controllers[slot], out);
    return true;
}

size_t net_info(net_info_t *out, size_t capacity)
{
    if (!out || !capacity) {
        return 0;
    }
    if (capacity > NET_INFO_MAX) {
        capacity = NET_INFO_MAX;
    }
    size_t count;
    const net_controller_t *controllers = net_controllers(&count);
    size_t written = 0;
    for (size_t i = 0; i < count && written < capacity; i++) {
        net_info_fill(&controllers[i], &out[written++]);
    }
    return written;
}

void net_log_record(const char *record, size_t length)
{
    net_runtime_t *r = runtime();
    if (!r || !net_runtime_guard_ok(r)) {
        return;
    }
    /* Validate every arena before queueing so a late guard failure does not leave earlier targets with a partial record fan-out. */
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (!net_guard_ok(n)) {
            net_guard_fail(r, "interface arena");
            return;
        }
    }
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (n->target.mode == NET_MODE_LOG) {
            net_queue_record(n, record, length);
        }
    }
}

static void service(net_runtime_t *r)
{
    if (!net_runtime_guard_ok(r)) {
        return;
    }
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (!net_guard_ok(n)) {
            net_guard_fail(r, "interface arena");
            return;
        }
        if (n->state != NET_RUNNING) {
            continue;
        }
        bool polled = net_driver_poll(n);
        if (!net_runtime_guard_ok(r) || !net_guard_ok(n)) {
            if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
                return;
            }
            net_guard_fail(r, "interface arena");
            return;
        }
        if (!polled) {
            n->state = NET_FAILED;
            continue;
        }
        uint64_t now = net_now();
        net_link_event_poll(n, now);
        if (n->state != NET_RUNNING) {
            continue;
        }
        if (n->gratuitous_arp_pending && !n->target.neighbor_static) {
            if (!net_link_settling(n, now) &&
                net_expired(now, n->gratuitous_arp_deadline)) {
                uint64_t retry = net_deadline(now, NET_ARP_RETRY_MS);
                if (net_send_blocked(n, now)) {
                    uint64_t blocked = net_send_blocked_until(n);
                    n->gratuitous_arp_deadline = blocked < retry ? blocked : retry;
                } else {
                    n->tx_busy = false;
                    if (net_arp_announce(n, now)) {
                        n->gratuitous_arp_pending = false;
                    } else if (!n->tx_busy) {
                        n->gratuitous_arp_deadline = retry;
                    }
                }
            }
        }
        if (n->target.mode == NET_MODE_LOG) {
            net_queue_service(n, now);
        } else {
            net_console_service(n, now);
        }
    }
}

static bool service_acquire(net_runtime_t *r)
{
    bool expected = false;
    return __atomic_compare_exchange_n(&r->servicing, &expected, true, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void service_release(net_runtime_t *r)
{
    __atomic_store_n(&r->servicing, false, __ATOMIC_RELEASE);
}

void net_poll(int cpu)
{
    net_runtime_t *r = runtime();
    if (!r || (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) ||
        __atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&r->owner, __ATOMIC_ACQUIRE) != cpu ||
        !service_acquire(r)) {
        return;
    }
    /* Re-check after acquiring the service lock: suspend or an owner change may have raced with service_acquire(). */
    if (net_runtime_guard_ok(r) &&
        !__atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&r->owner, __ATOMIC_ACQUIRE) == cpu) {
        service(r);
    }
    service_release(r);
}
void net_set_owner(int cpu)
{
    net_runtime_t *r = runtime();
    if (r) {
        __atomic_store_n(&r->owner, cpu, __ATOMIC_RELEASE);
    }
}
void net_suspend(void)
{
    net_runtime_t *r = runtime();
    if (!r) {
        return;
    }
    __atomic_store_n(&r->suspended, true, __ATOMIC_RELEASE);
    /* Service normally runs on the caller; allow a short handoff window if an
     * owner change is in progress, but never block relocation indefinitely. */
    uint64_t deadline = net_deadline(net_now(), NET_SUSPEND_HANDOFF_MS);
    for (unsigned spin = 0;
         __atomic_load_n(&r->servicing, __ATOMIC_ACQUIRE) && spin < NET_SUSPEND_SPINS;
         spin++) {
        if (net_expired(net_now(), deadline)) {
            break;
        }
        usleep(NET_POLL_INTERVAL_US);
    }
}
void net_resume(int cpu)
{
    net_runtime_t *r = runtime();
    if (!r) {
        return;
    }
    net_set_owner(cpu);
    __atomic_store_n(&r->suspended, false, __ATOMIC_RELEASE);
}
uint32_t net_flush(uint32_t timeout_ms)
{
    net_runtime_t *r = runtime();
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) ||
        !net_runtime_guard_ok(r)) {
        return 0;
    }
    if (timeout_ms > NET_FLUSH_MAX_MS) {
        timeout_ms = NET_FLUSH_MAX_MS;
    }
    uint64_t deadline = net_deadline(net_now(), timeout_ms);
    /* If the service lock is never acquired, report the whole set rather
     * than pretending the drain succeeded. */
    uint32_t remaining = r->count;
    for (unsigned tries = 0; tries < timeout_ms * (1000 / NET_POLL_INTERVAL_US) + 1; tries++) {
        if (service_acquire(r)) {
            service(r);
            uint32_t pending = 0;
            bool all_blocked = true;
            uint64_t blocked_until = 0;
            uint64_t now = net_now();
            for (unsigned i = 0; i < r->count; i++) {
                net_interface_t *n = (net_interface_t *)r->interfaces[i];
                if (n->state != NET_RUNNING) {
                    continue;
                }
                if (net_queue_pending(n) || net_driver_pending(n)) {
                    pending++;
                    uint64_t tx_deadline = net_send_blocked_until(n);
                    if (net_expired(now, tx_deadline)) {
                        all_blocked = false;
                    } else if (!blocked_until || tx_deadline < blocked_until) {
                        blocked_until = tx_deadline;
                    }
                }
            }
            remaining = pending;
            service_release(r);
            /* If every pending log interface is waiting past the flush deadline, stop instead of spinning out the timeout. */
            if (!pending || (all_blocked && blocked_until > deadline)) {
                return pending;
            }
        }
        if (net_expired(net_now(), deadline)) {
            return remaining;
        }
        usleep(NET_POLL_INTERVAL_US);
    }
    return remaining;
}
#define NET_SHUTDOWN_FLUSH_MS 250

void net_shutdown(void)
{
    net_runtime_t *r = runtime();
    if (!r) {
        return;
    }
    if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        net_suspend();
        return;
    }
    uint32_t pending = net_flush(NET_SHUTDOWN_FLUSH_MS);
    if (pending) {
        for (unsigned i = 0; i < r->count; i++) {
            net_interface_t *n = (net_interface_t *)r->interfaces[i];
            if (n->state == NET_RUNNING &&
                (net_queue_pending(n) || net_driver_pending(n))) {
                n->drain_incomplete = true;
            }
        }
    }
    net_suspend();
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        net_stop_started(n);
        if (n->state == NET_RUNNING) {
            n->state = NET_FAILED;
        }
        link_event_reset(n);
    }
}

bool net_reinit(int cpu)
{
    net_runtime_t *r = runtime();
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        return false;
    }
    net_shutdown();
    ipxe_compat_reset();
    bool ok = true;
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (!n->driver_base ||
            !net_arena_reset(&n->arena, n->driver_base)) {
            n->state = NET_FAILED;
            ok = false;
            continue;
        }
        if (!net_interface_reset_state(n)) {
            n->state = NET_FAILED;
            ok = false;
            continue;
        }
        if (!net_interface_start(r, n)) {
            ok = false;
        }
    }
    net_resume(cpu);
    return ok;
}

void net_screen_dirty(int first_row, int first_col, int last_row, int last_col)
{
    net_runtime_t *r = runtime();
    if (!r) {
        return;
    }
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (n->state == NET_RUNNING && n->target.mode == NET_MODE_CONSOLE) {
            net_console_dirty(n, first_row, first_col, last_row, last_col);
        }
    }
}
