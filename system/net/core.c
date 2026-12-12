// SPDX-License-Identifier: GPL-2.0-only

#include "net.h"
#include "net_internal.h"
#include "config.h"
#include "pci.h"
#include "memory.h"
#include "dma.h"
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

/* This arena owns only numeric references to selected interface arenas. */
typedef struct {
    uintptr_t interfaces[NET_MAX_TARGETS];
    volatile bool servicing;
    bool suspended;
    int owner;
    uint8_t count;
} net_runtime_t;
static net_arena_t runtime_arena;
static net_runtime_t *runtime(void)
{
    return runtime_arena.cpu ? (net_runtime_t *)runtime_arena.cpu : NULL;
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
    for (unsigned i = 0; i < cfg->count; i++) {
        if (!ready[i]) {
            continue;
        }
        net_driver_t driver = prepared[i].resources.controller.driver;
        size_t required = sizeof(net_interface_t) + net_driver_memory(driver);
        if (cfg->targets[i].mode == NET_MODE_LOG) {
            required += sizeof(net_queue_t);
        }
        size_t bytes = (required + NET_ARENA_ALIGN - 1) & ~(NET_ARENA_ALIGN - 1);
        size_t budget = net_driver_budget(driver);
        if (!budget || bytes > budget) {
            continue;
        }
        net_arena_t arena;
        if (!net_arena_create(&arena, bytes, NET_ARENA_ALIGN)) {
            continue;
        }
        uint32_t offset;
        net_interface_t *n = net_arena_take(&arena, sizeof(net_interface_t), 16, &offset);
        if (!n) {
            continue;
        }
        n->arena = arena;
        n->target = cfg->targets[i];
        n->target.id = *target_identity(cfg, i);
        n->resources = prepared[i].resources;
        n->state = NET_PREPARED;
        n->dirty_row = 0;
        r->interfaces[r->count++] = (uintptr_t)n;
        if (n->target.mode == NET_MODE_LOG) {
            net_queue_t *queue = net_arena_take(&n->arena, sizeof(net_queue_t), 16, &n->queue_offset);
            if (!queue) {
                n->state = NET_FAILED;
                continue;
            }
            for (unsigned slot = 0; slot < NET_QUEUE_RECORDS; slot++) {
                queue->sequence[slot] = slot;
            }
        }
        if (net_driver_start(n)) {
            n->started = true;
            n->state = NET_RUNNING;
        } else {
            if (n->started) {
                if (net_driver_stop(n)) {
                    n->state = NET_FAILED;
                } else {
                    net_driver_quarantine(n);
                }
                n->started = false;
            } else {
                n->state = NET_FAILED;
            }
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
        bool running = false;
        if (r) {
            for (unsigned j = 0; j < r->count; j++) {
                net_interface_t *n = (net_interface_t *)r->interfaces[j];
                if (n->state == NET_RUNNING && n->target.id.bus == id->bus &&
                    n->target.id.device == id->device &&
                    n->target.id.function == id->function) {
                    running = true;
                }
            }
        }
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

size_t net_info(net_info_t *out, size_t capacity)
{
    if (!out || !capacity) {
        return 0;
    }
    if (capacity > NET_INFO_MAX) {
        capacity = NET_INFO_MAX;
    }
    net_controller_t controllers[NET_MAX_CONTROLLERS];
    size_t count = net_pci_discover(controllers, NET_MAX_CONTROLLERS);
    const net_config_t *cfg = net_config_get();
    net_runtime_t *r = runtime();
    size_t written = 0;
    for (size_t i = 0; i < count && written < capacity; i++) {
        const net_controller_t *controller = &controllers[i];
        bool log_target = false;
        for (unsigned target = 0; target < cfg->count; target++) {
            const net_identity_t *id = target_identity(cfg, target);
            if (id->bus == controller->id.bus && id->device == controller->id.device &&
                id->function == controller->id.function) {
                if (cfg->targets[target].mode == NET_MODE_LOG) {
                    log_target = true;
                }
            }
        }
        bool running = false;
        if (r) {
            for (unsigned j = 0; j < r->count; j++) {
                net_interface_t *n = (net_interface_t *)r->interfaces[j];
                if (n->state == NET_RUNNING && n->target.mode == NET_MODE_LOG &&
                    n->target.id.bus == controller->id.bus && n->target.id.device == controller->id.device &&
                    n->target.id.function == controller->id.function) {
                    running = true;
                }
            }
        }
        out[written++] = (net_info_t){
            .bus = controller->id.bus,
            .device = controller->id.device,
            .function = controller->id.function,
            .vendor = controller->vendor,
            .device_id = controller->device,
            .revision = controller->revision,
            .driver = controller->driver,
            .selected = log_target && running,
        };
    }
    return written;
}

void net_log_record(const char *record, size_t length)
{
    net_runtime_t *r = runtime();
    if (!r) {
        return;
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
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (n->state != NET_RUNNING) {
            continue;
        }
        net_driver_poll(n);
        if (n->state != NET_RUNNING) {
            continue;
        }
        if (n->target.mode == NET_MODE_LOG) {
            net_queue_service(n);
        } else {
            net_console_service(n);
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
    if (!r || __atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) || __atomic_load_n(&r->owner, __ATOMIC_ACQUIRE) != cpu ||
        !service_acquire(r)) {
        return;
    }
    /* Re-check after acquiring the service lock: suspend or an owner change may have raced with service_acquire(). */
    if (!__atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) && __atomic_load_n(&r->owner, __ATOMIC_ACQUIRE) == cpu) {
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
    if (!r || __atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE)) {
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
        if (n->started) {
            if (net_driver_stop(n)) {
                n->state = NET_FAILED;
            } else {
                net_driver_quarantine(n);
            }
            n->started = false;
        } else if (n->state == NET_RUNNING) {
            n->state = NET_FAILED;
        }
    }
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
