// SPDX-License-Identifier: GPL-2.0-only

#include "net.h"
#include "net_internal.h"
#include "config.h"
#include "pci.h"
#include "memory.h"
#include "dma.h"
#include "mmio.h"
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
#include "time.h"
#include "../../lib/unistd.h"
#endif

#define NET_STATUS_GUARD_ROW 6
#define NET_STATUS_RUNTIME_ROW 7
#define NET_STATUS_COMPAT_ROW 9
#define NET_STATUS_COMPAT_TARGET_ROW 10
#define NET_STATUS_IOMMU_ROW 11
#define NET_STATUS_ERROR_ROW 12
#define NET_STATUS_ROW_START 13
#define NET_STATUS_LIST_ROWS 10

_Static_assert(NET_STATUS_INTX_ROW < NET_STATUS_GUARD_ROW &&
               NET_STATUS_GUARD_ROW < NET_STATUS_RUNTIME_ROW &&
               NET_STATUS_RUNTIME_ROW < NET_STATUS_COMPAT_ROW &&
               NET_STATUS_COMPAT_ROW < NET_STATUS_COMPAT_TARGET_ROW &&
               NET_STATUS_COMPAT_TARGET_ROW < NET_STATUS_IOMMU_ROW,
               "diagnostic rows stay distinct");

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
static net_skip_t init_skip[NET_MAX_TARGETS]; /* Why a target is unavailable, if known. */
static uint8_t init_prepare[NET_MAX_TARGETS]; /* net_prepare_reason_t for NET_SKIP_PREPARE. */
static uint8_t init_start[NET_MAX_TARGETS];   /* net_start_reason_t for NET_SKIP_START. */
static uint8_t init_mmio[NET_MAX_TARGETS];    /* MMIO failure reason for a start failure. */
static net_iommu_t iommu_desc;

static const net_identity_t *target_identity(const net_config_t *cfg, unsigned target)
{
    return resolved_valid[target] ? &resolved[target] : &cfg->targets[target].id;
}

static unsigned net_target_index(const net_config_t *cfg, const net_identity_t *id)
{
    for (unsigned target = 0; target < cfg->count; target++) {
        const net_identity_t *candidate = target_identity(cfg, target);
        if (candidate->bus == id->bus && candidate->device == id->device && candidate->function == id->function) {
            return target;
        }
    }
    return cfg->count;
}

#ifndef NET_HOSTED
/* Numeric status code so no runtime pointer into movable rodata is stored. */
typedef enum {
    NET_IOMMU_STATUS_NONE,
    NET_IOMMU_STATUS_PARSE_FAILED,
    NET_IOMMU_STATUS_ACTIVE,
    NET_IOMMU_STATUS_DISABLED,
    NET_IOMMU_STATUS_RESERVE_FAILED,
    NET_IOMMU_STATUS_DISABLE_FAILED,
} net_iommu_status_t;
static net_iommu_status_t iommu_status;

/* Clear one unit's translation enable bit. Returns 0 on failure. */
/* IOMMU remapping-unit registers and translation-enable bits. */
#define DMAR_GCMD   0x18
#define DMAR_GSTS   0x1c
#define DMAR_TE     UINT32_C(0x80000000)
#define IVRS_CTRL   0x18
#define IVRS_STATUS 0x20
#define IVRS_EN     UINT64_C(1)

static bool iommu_clear_and_wait(volatile void *control, volatile void *status,
                                 bool wide, uint64_t bit, bool *active,
                                 uint64_t deadline)
{
    uint64_t value = wide ? *(volatile uint64_t *)control : *(volatile uint32_t *)control;
    if (!(value & bit)) {
        return true;
    }
    *active = true;
    if (wide) {
        *(volatile uint64_t *)control = value & ~bit;
    } else {
        *(volatile uint32_t *)control = (uint32_t)(value & ~bit);
    }
    for (unsigned spin = 0; spin < NET_IOMMU_DISABLE_SPINS; spin++) {
        uint64_t current = wide ? *(volatile uint64_t *)status : *(volatile uint32_t *)status;
        if (!(current & bit)) {
            break;
        }
        if (net_expired(net_now(), deadline)) {
            break;
        }
        usleep(NET_POLL_INTERVAL_US);
    }
    uint64_t current = wide ? *(volatile uint64_t *)status : *(volatile uint32_t *)status;
    return !(current & bit);
}

static int iommu_unit_disable(net_iommu_kind_t kind, uint64_t base, bool *active)
{
    net_bar_t bar = {.base = base, .size = PAGE_SIZE, .index = 0, .prefetch = false};
    uintptr_t cpu = net_mmio_map(&bar, 0, PAGE_SIZE);
    if (!cpu) {
        return 0;
    }
    uint64_t deadline = net_deadline(net_now(), NET_IOMMU_DISABLE_MS);
    if (kind == NET_IOMMU_INTEL) {
        return iommu_clear_and_wait((volatile void *)(cpu + DMAR_GCMD),
                                    (volatile void *)(cpu + DMAR_GSTS),
                                    false, DMAR_TE, active, deadline);
    }
    if (kind == NET_IOMMU_AMD) {
        return iommu_clear_and_wait((volatile void *)(cpu + IVRS_CTRL),
                                    (volatile void *)(cpu + IVRS_STATUS),
                                    true, IVRS_EN, active, deadline);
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
            iommu_status = NET_IOMMU_STATUS_ACTIVE;
            return false;
        }
    }
    if (active) {
        iommu_status = NET_IOMMU_STATUS_DISABLED;
    }
    return true;
}
#endif

static net_controller_t controller_cache[NET_MAX_CONTROLLERS];
static size_t controller_count;
static bool controller_cached;

/* The target BARs must not overlap the loaded image.  Size comparisons avoid
 * base + size wraparound at the top of the address space. */
static bool target_bars_valid(const net_pci_resources_t *res, uint64_t image, uint64_t image_end)
{
    if (res->bar_count > NET_PCI_BAR_COUNT) {
        return false;
    }
    for (unsigned j = 0; j < res->bar_count; j++) {
        const net_bar_t *bar = &res->bars[j];
        if (bar->base < image_end &&
            (bar->base >= image || bar->size > image - bar->base)) {
            return false;
        }
    }
    return true;
}

static bool exclude_target_bars(const net_pci_resources_t *res)
{
    for (unsigned j = 0; j < res->bar_count; j++) {
        const net_bar_t *bar = &res->bars[j];
        if (!net_memory_exclude(bar->base, bar->size)) {
            return false;
        }
    }
    return true;
}

/* A per-target exclusion failure restores the outer checkpoint, then reapplies
 * the ranges of targets that were already accepted.  The boot path is
 * single-threaded, so one checkpoint is enough and no nested snapshot copy is
 * needed; net_memory_restore() deliberately leaves that checkpoint intact. */
static bool reapply_ready_target_bars(unsigned before)
{
    for (unsigned target = 0; target < before; target++) {
        if (ready[target] && !exclude_target_bars(&prepared[target].resources)) {
            return false;
        }
    }
    return true;
}

/* PCIe hotplug is not supported: the boot-time resource and MMIO model cannot absorb a device appearing after net_prepare().
 * Discover once and reuse the result for status and report snapshots. */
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
    memset(init_prepare, 0, sizeof init_prepare);
#ifndef NET_HOSTED
    if (!iommu_parsed) {
        iommu_status = NET_IOMMU_STATUS_PARSE_FAILED;
    }
#endif
    if (!cfg->count || !iommu_parsed) {
        return;
    }
    /* One outer checkpoint covers every target and IOMMU exclusion.  A target
     * failure restores it and reapplies earlier targets; an IOMMU failure
     * restores it after all targets have been abandoned. */
    if (!net_memory_save()) {
        for (unsigned target = 0; target < cfg->count; target++) {
            init_prepare[target] = NET_PREPARE_MEMORY;
        }
        return;
    }
    /* Descriptor verified; identity or translated IOVA applies. */
    size_t count;
    const net_controller_t *controllers = net_controllers(&count);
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
            const net_controller_t *c = &controllers[i];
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
    uint64_t image = (uintptr_t)_start, image_end = (uintptr_t)_end;
    for (unsigned target = 0; target < cfg->count; target++) {
        if (selected[target] < 0) {
            init_prepare[target] = NET_PREPARE_SELECT;
            continue;
        }
        const net_controller_t *c = &controllers[selected[target]];
        if (!net_pci_prepare(c, &prepared[target])) {
            init_prepare[target] = prepared[target].reason;
            continue;
        }
        if (!target_bars_valid(&prepared[target].resources, image, image_end)) {
            init_prepare[target] = NET_PREPARE_IMAGE;
            net_pci_release(&prepared[target]);
            continue;
        }
        if (!exclude_target_bars(&prepared[target].resources)) {
            init_prepare[target] = NET_PREPARE_MEMORY;
            net_pci_release(&prepared[target]);
            net_memory_restore();
            if (!reapply_ready_target_bars(target)) {
                net_memory_restore();
                for (unsigned j = 0; j < target; j++) {
                    if (ready[j]) {
                        net_pci_release(&prepared[j]);
                        init_prepare[j] = NET_PREPARE_MEMORY;
                        ready[j] = false;
                    }
                }
                changed = false;
                break;
            }
            continue;
        }
        ready[target] = true;
        changed = true;
    }
    if (changed) {
#ifndef NET_HOSTED
        bool iommu_exclusions_ok = true;
        for (unsigned i = 0; i < iommu_desc.unit_count; i++) {
            if (!net_memory_exclude(iommu_desc.units[i], PAGE_SIZE)) {
                iommu_status = NET_IOMMU_STATUS_RESERVE_FAILED;
                iommu_exclusions_ok = false;
                break;
            }
        }
        if (!iommu_exclusions_ok) {
            /* No heap or MMIO allocation has occurred since the exclusions,
             * so restoring the saved map also restores heap consistency. */
            net_memory_restore();
            for (unsigned target = 0; target < cfg->count; target++) {
                if (ready[target]) {
                    net_pci_release(&prepared[target]);
                    init_prepare[target] = NET_PREPARE_IOMMU;
                }
                ready[target] = false;
            }
        } else {
#endif
            heap_init(); /* Before SMP/USB, so no cached allocation is invalidated. */
#ifndef NET_HOSTED
            if (!iommu_apply(&iommu_desc)) {
                /* iommu_apply() normally records the unit-specific reason;
                 * keep a status even if a future path returns without one. */
                if (iommu_status == NET_IOMMU_STATUS_NONE) {
                    iommu_status = NET_IOMMU_STATUS_DISABLE_FAILED;
                }
                /* Keep the exclusions, heap state and any MMIO page tables
                 * created during the attempt consistent. Reserving those
                 * pages is safer than returning them to the heap or test map
                 * while split tables still reference them. */
                for (unsigned target = 0; target < cfg->count; target++) {
                    if (ready[target]) {
                        net_pci_release(&prepared[target]);
                        init_prepare[target] = NET_PREPARE_IOMMU;
                    }
                    ready[target] = false;
                }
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
    if (!net_interface_link_up(interface) || net_link_settling(interface, now)) {
        return true;
    }
    return net_send_blocked(interface, now);
}
#endif

#define NET_GUARD_MESSAGE_MAX 80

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
    bool guard_pending;
    bool guard_compat;
    int owner;
    uint8_t count;
    char guard_message[NET_GUARD_MESSAGE_MAX];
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
    if (n && n->guard_offset) {
        uint32_t *words = net_guard_words(n);
        for (unsigned i = 0; i < NET_ARENA_GUARD_WORDS; i++) {
            words[i] = NET_ARENA_GUARD_MAGIC;
        }
    }
}

static bool net_guard_ok(const net_interface_t *n)
{
    if (n && n->guard_offset) {
        const uint32_t *words = net_guard_words(n);
        for (unsigned i = 0; i < NET_ARENA_GUARD_WORDS; i++) {
            if (words[i] != NET_ARENA_GUARD_MAGIC) {
                return false;
            }
        }
    }
    return true;
}

static net_interface_t *net_find_interface(net_runtime_t *r, const net_identity_t *id)
{
    if (!r) {
        return NULL;
    }
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (!net_guard_ok(n)) {
            continue;
        }
        if (n->target.id.bus == id->bus && n->target.id.device == id->device &&
            n->target.id.function == id->function) {
            return n;
        }
    }
    return NULL;
}

#if !defined(NET_HOSTED) && CONFIG_NET_DIAGS
static const char *net_compat_op_name(enum ipxe_compat_fault_op operation)
{
    switch (operation) {
    case IPXE_COMPAT_OP_FREE:
        return "free";
    case IPXE_COMPAT_OP_MAP:
        return "map";
    case IPXE_COMPAT_OP_ENTER:
        return "enter";
    case IPXE_COMPAT_OP_VALIDATE:
        return "validate";
    case IPXE_COMPAT_OP_SET_CONTEXT:
        return "set";
    case IPXE_COMPAT_OP_TX:
        return "tx";
    case IPXE_COMPAT_OP_NONE:
        break;
    }
    return "none";
}

static void net_report_compat_fault(net_runtime_t *r, const char *where)
{
    struct ipxe_compat_fault_detail detail;
    ipxe_compat_fault_detail(&detail);
    net_interface_t *iface = NULL;
    if (r && detail.iface) {
        for (unsigned i = 0; i < r->count; i++) {
            net_interface_t *n = (net_interface_t *)r->interfaces[i];
            if ((uintptr_t)n == detail.iface) {
                iface = n;
                break;
            }
        }
    }
    printf(NET_STATUS_COMPAT_ROW, 0, "netconsole: %s slot=%i op=%s magic=%08x/%08x",
           where, detail.slot, net_compat_op_name(detail.operation),
           (uintptr_t)detail.magic, (uintptr_t)detail.expected_magic);
    if (iface) {
        printf(NET_STATUS_COMPAT_TARGET_ROW, 0,
               "netconsole: compat target pci:%02x:%02x.%x tail=%08x/%08x",
               (uintptr_t)iface->target.id.bus,
               (uintptr_t)iface->target.id.device,
               (uintptr_t)iface->target.id.function,
               (uintptr_t)detail.tail_magic,
               (uintptr_t)detail.expected_tail_magic);
    } else if (detail.iface) {
        printf(NET_STATUS_COMPAT_TARGET_ROW, 0,
               "netconsole: compat target iface=0x%x tail=%08x/%08x",
               detail.iface, (uintptr_t)detail.tail_magic,
               (uintptr_t)detail.expected_tail_magic);
    } else {
        printf(NET_STATUS_COMPAT_TARGET_ROW, 0,
               "netconsole: compat target none tail=%08x/%08x",
               (uintptr_t)detail.tail_magic,
               (uintptr_t)detail.expected_tail_magic);
    }
}
#endif

#if defined(TEST_GUARD_CORRUPTION) && !defined(NET_HOSTED)
#define NET_FAULT_DELAY_MS 5000
#define NET_FAULT_VARIANTS 10

static unsigned net_fault_variant(void)
{
    static unsigned variant;
    static bool selected;
    if (!selected) {
        variant = (unsigned)(get_tsc() % NET_FAULT_VARIANTS);
        selected = true;
    }
    return variant;
}

static struct ipxe_compat_context *net_fault_active_compat(net_runtime_t *r)
{
    for (unsigned i = 0; i < NET_MAX_TARGETS; i++) {
        if (r->compat[i].magic == IPXE_COMPAT_CONTEXT_MAGIC && r->compat[i].iface) {
            return &r->compat[i];
        }
    }
    return &r->compat[0];
}

static void net_fault_corrupt_compat(net_runtime_t *r, unsigned variant)
{
    struct ipxe_compat_context *ctx = net_fault_active_compat(r);
    switch (variant) {
    case 3: /* magic, matching target */
        ctx->magic ^= 1;
        break;
    case 4: /* tail magic, matching target */
        ctx->tail_magic ^= 1;
        break;
    case 5: /* phys count, matching target */
        ctx->phys_count = IPXE_COMPAT_PHYS_MAX + 1;
        break;
    case 6: /* magic, non-matching target */
        ctx->magic ^= 1;
        ctx->iface = (struct net_interface *)(uintptr_t)0x5a5a;
        break;
    default: /* tail magic, no target */
        ctx->tail_magic ^= 1;
        ctx->iface = NULL;
        break;
    }
}

static void net_fault_corrupt_midrun(net_runtime_t *r, unsigned variant)
{
    if (variant == 0) {
        r->compat_guard_before ^= 1;
    } else if (variant == 1) {
        r->compat_guard_after ^= 1;
    } else if (variant == 2) {
        if (r->count) {
            net_interface_t *n = (net_interface_t *)r->interfaces[0];
            if (n->guard_offset) {
                net_guard_words(n)[0] = 0;
            }
        }
    } else {
        net_fault_corrupt_compat(r, variant);
    }
}
#endif

static void net_guard_fail(net_runtime_t *r, const char *where, bool compat)
{
    if (!r) {
        return;
    }
    __atomic_store_n(&r->guard_failed, true, __ATOMIC_RELEASE);
    /* Atomic test-and-set claims the first failure; only it records the
     * message, then publishes it as pending for an outer context to report. */
    if (__atomic_exchange_n(&r->guard_reported, true, __ATOMIC_ACQ_REL)) {
        return;
    }
    size_t i = 0;
    if (where) {
        while (i + 1 < sizeof r->guard_message && where[i]) {
            r->guard_message[i] = where[i];
            i++;
        }
    }
    r->guard_message[i] = '\0';
    r->guard_compat = compat;
    __atomic_store_n(&r->guard_pending, true, __ATOMIC_RELEASE);
}

static void net_guard_report(net_runtime_t *r)
{
    if (!r || !__atomic_load_n(&r->guard_pending, __ATOMIC_ACQUIRE)) {
        return;
    }
    /* Test-and-set lets only one outer context report the pending failure. */
    if (!__atomic_exchange_n(&r->guard_pending, false, __ATOMIC_ACQ_REL)) {
        return;
    }
#ifndef NET_HOSTED
#if CONFIG_NET_DIAGS
    if (r->guard_compat) {
        net_report_compat_fault(r, r->guard_message);
    } else
#endif
    {
        printf(NET_STATUS_GUARD_ROW, 0, "netconsole: guard failure: %s", r->guard_message);
    }
#if defined(TEST_GUARD_CORRUPTION) && !defined(NET_HOSTED)
    printf(0, 66, "v=%u", net_fault_variant());
#endif
#endif
}

static bool net_runtime_guard_ok(net_runtime_t *r)
{
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        return false;
    }
    if (r->compat_guard_before != NET_RUNTIME_GUARD_MAGIC || r->compat_guard_after != NET_RUNTIME_GUARD_MAGIC) {
        net_guard_fail(r, "runtime arena", false);
        return false;
    }
    ipxe_compat_validate();
    if (ipxe_compat_faulted()) {
        const char *where = "compat context";
        switch (ipxe_compat_fault_reason()) {
        case IPXE_COMPAT_FAULT_FREE_UNKNOWN:
            where = "compat free";
            break;
        case IPXE_COMPAT_FAULT_FREE_DOUBLE:
            where = "compat double free";
            break;
        case IPXE_COMPAT_FAULT_CONTEXT_MAGIC:
            where = "compat magic";
            break;
        case IPXE_COMPAT_FAULT_CONTEXT_TAIL_MAGIC:
            where = "compat tail magic";
            break;
        case IPXE_COMPAT_FAULT_CONTEXT_PHYS:
            where = "compat phys count";
            break;
        case IPXE_COMPAT_FAULT_TX_UNQUEUED:
            where = "compat TX queue";
            break;
        case IPXE_COMPAT_FAULT_DMA_UNMAPPED:
            where = "compat DMA map";
            break;
        case IPXE_COMPAT_FAULT_DMA_RANGE:
            where = "compat DMA range";
            break;
        case IPXE_COMPAT_FAULT_CONTEXT_SLOT:
            where = "compat context slot";
            break;
        case IPXE_COMPAT_FAULT_NONE:
            break;
        }
        net_guard_fail(r, where, true);
        return false;
    }
    return true;
}

#if defined(TEST_GUARD_CORRUPTION) && !defined(NET_HOSTED)
static void net_fault_init(net_runtime_t *r)
{
    unsigned variant = net_fault_variant();
    if (variant == 8) {
        r->compat_guard_before ^= 1;
        (void)net_runtime_guard_ok(r);
    } else if (variant == 9) {
        net_fault_corrupt_compat(r, 3);
        (void)net_runtime_guard_ok(r);
    }
}

static void net_fault_poll(net_runtime_t *r)
{
    static bool started;
    static uint64_t start;
    static bool injected;
    unsigned variant = net_fault_variant();
    if (variant >= 8 || injected) {
        return;
    }
    uint64_t now = net_now();
    if (!started) {
        started = true;
        start = now;
        return;
    }
    if (now - start < NET_FAULT_DELAY_MS) {
        return;
    }
    injected = true;
    net_fault_corrupt_midrun(r, variant);
}
#endif

static bool net_runtime_check(net_runtime_t *r, net_interface_t *n, const char *phase)
{
    if (net_runtime_guard_ok(r)) {
        return true;
    }
#ifndef NET_HOSTED
    printf(NET_STATUS_RUNTIME_ROW, 0, "netconsole: compat %s pci:%02x:%02x.%x", phase,
           n->target.id.bus, n->target.id.device, n->target.id.function);
#else
    (void)n;
    (void)phase;
#endif
    net_interface_set_state(n, NET_FAILED);
    return false;
}

void net_log_link_event(const net_link_event_t *event) __attribute__((weak));
#ifdef NET_HOSTED
static net_link_event_handler_t link_event_handler = net_log_link_event;
#endif

static bool link_event_lock(net_interface_t *n)
{
    bool expected = false;
    return __atomic_compare_exchange_n(&n->link_event_lock, &expected, true, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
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
        /* A stuck lock means the link state cannot be trusted. */
        net_interface_set_state(n, NET_FAILED);
        return;
    }
    net_interface_set_link_up(n, false);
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
        __atomic_store_n(&n->neighbor_valid, true, __ATOMIC_RELAXED);
        n->neighbor_expires = UINT64_MAX;
        n->neighbor_max = UINT64_MAX;
        __atomic_store_n(&n->arp_retries, 0, __ATOMIC_RELAXED);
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
        net_interface_set_state(n, NET_FAILED);
        return;
    }
    if (net_interface_link_up(n) != up) {
        net_interface_set_link_up(n, up);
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
                net_neighbor_invalidate(n);
            }
            n->link_down_pending = true;
            n->link_down_time_set = false;
            n->link_down_seq = ++n->link_event_seq;
        }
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
        net_interface_set_state(n, NET_FAILED);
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

static void link_event_fill(net_link_event_t *event, net_interface_t *n, bool up, uint32_t time_ms, uint32_t seq)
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
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint32_t now = (uint32_t)net_now();
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (!net_guard_ok(n)) {
            continue;
        }
        net_link_event_t events[2];
        unsigned count = 0;
        if (!link_event_acquire(n)) {
            net_interface_set_state(n, NET_FAILED);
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
        /* wrap-safe comparison */
        if (count == 2 && (int32_t)(events[0].seq - events[1].seq) > 0) {
            net_link_event_t swap = events[0];
            events[0] = events[1];
            events[1] = swap;
        }
        for (unsigned j = 0; j < count; j++) {
            handler(&events[j]);
        }
    }
}

static void net_skip_remaining(const net_config_t *cfg, unsigned first)
{
    for (unsigned j = first; j < cfg->count; j++) {
        if (ready[j]) {
            init_skip[j] = NET_SKIP_GUARD;
        }
    }
}

static void net_stop_started(net_interface_t *n)
{
    if (n->started) {
        if (net_driver_stop_failed(n)) {
            net_driver_quarantine(n);
        } else {
            net_interface_set_state(n, NET_FAILED);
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
    __atomic_store_n(&queue->corrupt, false, __ATOMIC_RELAXED);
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
    net_interface_set_state(n, NET_PREPARED);
    n->stopping = false;
    n->started = false;
    n->tx_busy = false;
    __atomic_store_n(&n->drain_incomplete, false, __ATOMIC_RELAXED);
    net_guard_write(n);
    net_interface_set_link_up(n, false);
    link_event_reset(n);
    net_neighbor_invalidate(n);
    __atomic_store_n(&n->arp_retries, 0, __ATOMIC_RELAXED);
    n->arp_deadline = 0;
#if CONFIG_NET_RX
    n->rx_poll_deadline = 0;
#endif
    net_tx_deadline_store(n, 0);
    n->loss_deadline = 0;
    n->redraw_deadline = 0;
    n->ip_id = 0;
    __atomic_store_n(&n->records_lost, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->loss_reported, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->loss_lock, false, __ATOMIC_RELAXED);
    __atomic_store_n(&n->loss_ts_ds, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->loss_ts_valid, false, __ATOMIC_RELAXED);
    __atomic_store_n(&n->duplicate_ip, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->arp_misses, 0, __ATOMIC_RELAXED);
#if CONFIG_NET_RX
    n->arp_reply_deadline = 0;
    __atomic_store_n(&n->arp_reply_drops, 0, __ATOMIC_RELAXED);
#endif
    __atomic_store_n(&n->tx_errors, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->rx_drops, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->rx_other, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&n->link_drops, 0, __ATOMIC_RELAXED);
    n->dirty_row = 0;
    memset(n->dirty, 0, sizeof(n->dirty));
    memset(n->neighbor, 0, sizeof(n->neighbor));
    static_neighbor_apply(n);
    net_diag_clear(n);
    return net_queue_reset(n);
}

typedef enum {
    NET_START_OK,
    NET_START_FAILED,
    NET_START_BROKEN,
    NET_START_ABORT,
} net_start_result_t;

static net_start_result_t net_interface_start(net_runtime_t *r, net_interface_t *n, unsigned target, bool reinit)
{
    const net_config_t *cfg = net_config_get();
    if (!net_runtime_check(r, n, reinit ? "reinit before" : "before")) {
        return NET_START_ABORT;
    }
    net_mmio_reason_clear();
    net_start_reason_t start_reason = NET_START_NONE;
    if (net_driver_start(n, &start_reason)) {
        if (!net_guard_ok(n)) {
            net_guard_fail(r, "interface arena", false);
            net_interface_set_state(n, NET_FAILED);
            return NET_START_BROKEN;
        }
        if (!net_runtime_check(r, n, reinit ? "reinit start" : "start")) {
            return NET_START_ABORT;
        }
        net_interface_set_state(n, NET_RUNNING);
        net_link_event_poll(n, net_now());
        if (!net_runtime_check(r, n, reinit ? "reinit link" : "link")) {
            return NET_START_ABORT;
        }
        net_driver_diag(n);
#if CONFIG_NET_DIAGS
        if (!net_runtime_check(r, n, reinit ? "reinit diag" : "diag")) {
            return NET_START_ABORT;
        }
#endif
    } else {
        if (target < cfg->count) {
            init_skip[target] = NET_SKIP_START;
            init_start[target] = (uint8_t)start_reason;
            init_mmio[target] = (uint8_t)net_mmio_reason();
        }
        net_stop_started(n);
        if (net_interface_state(n) != NET_QUARANTINED) {
            net_interface_set_state(n, NET_FAILED);
        }
        link_event_reset(n);
    }
    if (!net_runtime_check(r, n, reinit ? "reinit after" : "after")) {
        return NET_START_ABORT;
    }
    return net_interface_state(n) == NET_RUNNING ? NET_START_OK : NET_START_FAILED;
}

void net_init(void)
{
    const net_config_t *cfg = net_config_get();
    memset(init_skip, 0, sizeof init_skip);
    memset(init_start, 0, sizeof init_start);
    memset(init_mmio, 0, sizeof init_mmio);
    bool any = false;
    for (unsigned i = 0; i < cfg->count; i++) {
        any = any || ready[i];
        if (!ready[i]) {
            init_skip[i] = NET_SKIP_PREPARE;
        }
    }
    if (!any) {
        return;
    }
    if (!net_arena_create(&runtime_arena, sizeof(net_runtime_t), NET_ARENA_ALIGN)) {
        for (unsigned i = 0; i < cfg->count; i++) {
            if (ready[i]) {
                init_skip[i] = NET_SKIP_ARENA;
            }
        }
        return;
    }
    net_runtime_t *r = runtime();
    r->compat_guard_before = NET_RUNTIME_GUARD_MAGIC;
    r->compat_guard_after = NET_RUNTIME_GUARD_MAGIC;
    __atomic_store_n(&r->guard_failed, false, __ATOMIC_RELAXED);
    __atomic_store_n(&r->guard_reported, false, __ATOMIC_RELAXED);
    __atomic_store_n(&r->guard_pending, false, __ATOMIC_RELAXED);
    r->guard_compat = false;
    memset(r->guard_message, 0, sizeof r->guard_message);
    ipxe_compat_bind_contexts(r->compat, NET_MAX_TARGETS);
    unsigned i;
    for (i = 0; i < cfg->count; i++) {
        if (!ready[i]) {
            init_skip[i] = NET_SKIP_PREPARE;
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
        /* Independent DMA alignment can consume up to a page between regions; keep one spare page. */
        bytes += NET_ARENA_ALIGN;
        size_t budget = net_driver_budget(driver);
        if (!budget || bytes > budget) {
            init_skip[i] = NET_SKIP_BUDGET;
            continue;
        }
        net_arena_t arena;
        if (!net_arena_create(&arena, bytes, NET_ARENA_ALIGN) || arena.size < NET_ARENA_GUARD_SIZE) {
            init_skip[i] = NET_SKIP_ARENA;
            continue;
        }
        arena.size -= NET_ARENA_GUARD_SIZE;
        uint32_t guard_offset = arena.size;
        uint32_t offset;
        net_interface_t *n = net_arena_take(&arena, sizeof(net_interface_t), 16, &offset);
        if (!n) {
            init_skip[i] = NET_SKIP_ARENA;
            continue;
        }
        n->arena = arena;
        n->guard_offset = guard_offset;
        n->target = cfg->targets[i];
        n->target.id = *target_identity(cfg, i);
        n->resources = prepared[i].resources;
        n->index = r->count;
        n->queue_offset = 0;
        n->frame_offset = 0;
        net_guard_write(n);
        /* Keep allocation failures in the runtime list so status/report
         * snapshots can identify the refused target and its NET_FAILED state. */
        r->interfaces[r->count++] = (uintptr_t)n;
        uint32_t alloc_base = n->arena.used;
        if (n->target.mode == NET_MODE_LOG && !net_arena_take(&n->arena, sizeof(net_queue_t), 16, &n->queue_offset)) {
            init_skip[i] = NET_SKIP_ARENA;
            net_interface_set_state(n, NET_FAILED);
            continue;
        }
        if (!net_arena_take(&n->arena, sizeof(net_udp_frame_t), 16, &n->frame_offset)) {
            init_skip[i] = NET_SKIP_ARENA;
            /* Release the log queue; the failed target stays registered. */
            (void)net_arena_reset(&n->arena, alloc_base);
            n->queue_offset = 0;
            n->frame_offset = 0;
            net_interface_set_state(n, NET_FAILED);
            continue;
        }
        n->driver_base = n->arena.used;
        if (!net_interface_reset_state(n)) {
            init_skip[i] = NET_SKIP_ARENA;
            /* Release the queue and frame; the failed target stays registered. */
            (void)net_arena_reset(&n->arena, alloc_base);
            n->driver_base = 0;
            n->queue_offset = 0;
            n->frame_offset = 0;
            net_interface_set_state(n, NET_FAILED);
            continue;
        }
        net_start_result_t started = net_interface_start(r, n, i, false);
        if (started == NET_START_ABORT || started == NET_START_BROKEN) {
            goto guard_abort;
        }
        /* Every reservation remains excluded, including failed/quarantined hardware. */
    }
#if defined(TEST_GUARD_CORRUPTION) && !defined(NET_HOSTED)
    net_fault_init(r);
#endif
    return;
guard_abort:
    net_skip_remaining(cfg, i + 1);
}

static const char *net_skip_reason(net_skip_t skip)
{
    static const char reasons[][8] = {"budget", "arena", "prepare", "start", "guard"};
    _Static_assert(sizeof reasons / sizeof reasons[0] == NET_SKIP_GUARD, "skip reason table covers the enum");
    return skip >= 1 && skip <= sizeof reasons / sizeof reasons[0] ? reasons[skip - 1] : NULL;
}

void net_show_status(void)
{
    const net_config_t *cfg = net_config_get();
    net_runtime_t *r = runtime();
    net_guard_report(r);
    if (cfg->errors) {
        printf(NET_STATUS_ERROR_ROW, 0, "netconsole: %i invalid parameter(s)", cfg->errors);
    }
#ifndef NET_HOSTED
    if (iommu_status != NET_IOMMU_STATUS_NONE) {
        const char *status = "";
        switch (iommu_status) {
        case NET_IOMMU_STATUS_PARSE_FAILED:
            status = "IOMMU table parse failed";
            break;
        case NET_IOMMU_STATUS_ACTIVE:
            status = "IOMMU translation active; netconsole disabled";
            break;
        case NET_IOMMU_STATUS_DISABLED:
            status = "IOMMU translation disabled for this run";
            break;
        case NET_IOMMU_STATUS_RESERVE_FAILED:
            status = "IOMMU page reservation failed";
            break;
        case NET_IOMMU_STATUS_DISABLE_FAILED:
            status = "IOMMU translation disable failed";
            break;
        case NET_IOMMU_STATUS_NONE:
            break;
        }
        if (status[0]) {
            printf(NET_STATUS_IOMMU_ROW, 0, "netconsole: %s", status);
        }
    }
#endif
    unsigned list_rows = 0;
    if (cfg->list) {
        size_t count;
        const net_controller_t *controllers = net_controllers(&count);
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
            const net_controller_t *c = &controllers[i];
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
    for (unsigned i = 0; i < cfg->count; i++) {
        const net_identity_t *id = target_identity(cfg, i);
        net_interface_t *target = net_find_interface(r, id);
        bool running = target && net_interface_state(target) == NET_RUNNING;
        const char *reason = net_skip_reason(init_skip[i]);
        const char *mode = cfg->targets[i].mode == NET_MODE_LOG ? "log" : "console";
        unsigned row = status_row + i;
        unsigned col;
        if (cfg->targets[i].select == NET_SELECT_DEVICE) {
            if (!resolved_valid[i]) {
                col = printf(row, 0, "netconsole: pci:d%uf%u unavail mode=%s",
                             (uintptr_t)cfg->targets[i].select_device,
                             (uintptr_t)cfg->targets[i].select_function, mode);
            } else {
                col = printf(row, 0, "netconsole: pci:d%uf%u -> 0000:%02x:%02x.%x %s mode=%s",
                             (uintptr_t)cfg->targets[i].select_device,
                             (uintptr_t)cfg->targets[i].select_function,
                             (uintptr_t)id->bus, (uintptr_t)id->device,
                             (uintptr_t)id->function,
                             running ? "running" : "unavail", mode);
            }
        } else {
            col = printf(row, 0, "netconsole: pci:0000:%02x:%02x.%x %s mode=%s",
                         (uintptr_t)id->bus, (uintptr_t)id->device,
                         (uintptr_t)id->function,
                         running ? "running" : "unavail", mode);
        }
        if (!running && reason) {
            if (init_skip[i] == NET_SKIP_PREPARE && init_prepare[i] && col + 17 <= SCREEN_WIDTH) {
                col = printf(row, col, " skip=%s,%u", reason, (uintptr_t)init_prepare[i]);
            } else if (col + 15 <= SCREEN_WIDTH) {
                col = printf(row, col, " skip=%s", reason);
            }
        } else if (!running && target) {
            col = printf(row, col, " state=%i", (int)net_interface_state(target));
        }
        if (!running && init_skip[i] == NET_SKIP_START && init_start[i] && col + 8 <= SCREEN_WIDTH) {
            col = printf(row, col, " start=%u", (uintptr_t)init_start[i]);
        }
        if (!running && init_mmio[i] && col + 7 <= SCREEN_WIDTH) {
            col = printf(row, col, " mmio=%u", (uintptr_t)init_mmio[i]);
        }
        if (target && __atomic_load_n(&target->drain_incomplete, __ATOMIC_RELAXED) &&
            col + 6 <= SCREEN_WIDTH) {
            printf(row, col, " drain");
        }
    }
}

static void net_info_fill(const net_controller_t *controller, net_info_t *out,
                          uint64_t now)
{
    const net_config_t *cfg = net_config_get();
    net_runtime_t *r = runtime();
    *out = (net_info_t){
        .index = NET_INDEX_UNSET,
        .bus = controller->id.bus,
        .device = controller->id.device,
        .function = controller->id.function,
        .vendor = controller->vendor,
        .device_id = controller->device,
        .revision = controller->revision,
        .driver = controller->driver,
        .state = NET_UNUSED,
        .mode = NET_MODE_UNSET,
    };
    unsigned target = net_target_index(cfg, &controller->id);
    if (target < cfg->count) {
        out->mode = cfg->targets[target].mode;
        out->skip = (uint8_t)init_skip[target];
        out->prepare = init_prepare[target];
        out->start = init_start[target];
        out->mmio = init_mmio[target];
    }
    const net_interface_t *n = net_find_interface(r, &controller->id);
    if (n) {
        /* Each mutable field is loaded with a relaxed atomic so the snapshot
         * is per-field consistent, not transactionally coherent across fields. */
        out->state = net_interface_state(n);
        out->index = n->index;
        out->link_up = net_interface_link_up(n);
        out->neighbor_valid = __atomic_load_n(&n->neighbor_valid, __ATOMIC_RELAXED);
        out->arp_retries = __atomic_load_n(&n->arp_retries, __ATOMIC_RELAXED);
        out->records_lost = __atomic_load_n(&n->records_lost, __ATOMIC_RELAXED);
        out->loss_ts_ds = __atomic_load_n(&n->loss_ts_ds, __ATOMIC_RELAXED);
        out->loss_ts_valid = __atomic_load_n(&n->loss_ts_valid, __ATOMIC_RELAXED);
        out->drain_incomplete = __atomic_load_n(&n->drain_incomplete, __ATOMIC_RELAXED);
        out->queue_depth = net_queue_depth(n);
        if (out->state == NET_RUNNING) {
            uint64_t tx_deadline = net_tx_deadline_load(n);
            uint64_t wait = net_expired(now, tx_deadline) ? 0 : tx_deadline - now;
            out->tx_wait = wait > UINT32_MAX ? UINT32_MAX : (uint32_t)wait;
        }
        /* Counter snapshot; each load is relaxed and independent. */
        out->duplicate_ip = __atomic_load_n(&n->duplicate_ip, __ATOMIC_RELAXED);
        out->arp_misses = __atomic_load_n(&n->arp_misses, __ATOMIC_RELAXED);
#if CONFIG_NET_RX
        out->arp_reply_drops = __atomic_load_n(&n->arp_reply_drops, __ATOMIC_RELAXED);
#endif
        out->tx_errors = __atomic_load_n(&n->tx_errors, __ATOMIC_RELAXED);
        out->rx_drops = __atomic_load_n(&n->rx_drops, __ATOMIC_RELAXED);
        out->rx_other = __atomic_load_n(&n->rx_other, __ATOMIC_RELAXED);
        out->link_drops = __atomic_load_n(&n->link_drops, __ATOMIC_RELAXED);
    }
    net_diag_copy(out, n);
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
    net_info_fill(&controllers[slot], out, net_now());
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
    uint64_t now = net_now();
    size_t written = 0;
    for (size_t i = 0; i < count && written < capacity; i++) {
        net_info_fill(&controllers[i], &out[written++], now);
    }
    return written;
}

/* Refresh driver diagnostics so a later net_info() reports runtime state. */
void net_diag_refresh(void)
{
#if CONFIG_NET_DIAGS
    net_runtime_t *r = runtime();
    if (!r || !net_runtime_guard_ok(r)) {
        return;
    }
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (!net_guard_ok(n)) {
            continue;
        }
        if (net_interface_state(n) == NET_RUNNING) {
            net_driver_diag(n);
            if (!net_runtime_guard_ok(r) || !net_guard_ok(n)) {
                if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
                    return;
                }
                net_guard_fail(r, "interface arena", false);
                return;
            }
        }
    }
#endif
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
            net_guard_fail(r, "interface arena", false);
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

static unsigned service_start;

static void service(net_runtime_t *r)
{
    if (!net_runtime_guard_ok(r)) {
        return;
    }
    /* Rotate the first interface so a slow poll cannot always delay the same later target. */
    unsigned start = service_start;
    unsigned i = start;
    for (unsigned k = 0; k < r->count; k++) {
        unsigned slot = i;
        if (++i == r->count) {
            i = 0;
        }
        net_interface_t *n = (net_interface_t *)r->interfaces[slot];
        if (!net_guard_ok(n)) {
            net_guard_fail(r, "interface arena", false);
            return;
        }
        if (net_interface_state(n) != NET_RUNNING || n->stopping) {
            continue;
        }
        bool polled = net_driver_poll(n);
        if (!net_runtime_guard_ok(r) || !net_guard_ok(n)) {
            if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
                return;
            }
            net_guard_fail(r, "interface arena", false);
            return;
        }
        if (!polled) {
            net_interface_set_state(n, NET_FAILED);
            continue;
        }
        uint64_t now = net_now();
        net_link_event_poll(n, now);
        if (net_interface_state(n) != NET_RUNNING) {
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
    if (r->count) {
        service_start = start + 1;
        if (service_start == r->count) {
            service_start = 0;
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
    if (!r || __atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE)) {
        return;
    }
#if defined(TEST_GUARD_CORRUPTION) && !defined(NET_HOSTED)
    net_fault_poll(r);
#endif
    if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        net_guard_report(r);
        return;
    }
    if (__atomic_load_n(&r->owner, __ATOMIC_ACQUIRE) != cpu || !service_acquire(r)) {
        return;
    }
    /* Re-check after acquiring the service lock: suspend or an owner change may have raced with service_acquire(). */
    if (net_runtime_guard_ok(r) && !__atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) && __atomic_load_n(&r->owner, __ATOMIC_ACQUIRE) == cpu) {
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

bool net_suspend(void)
{
    net_runtime_t *r = runtime();
    if (!r) {
        return true;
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
    /* On timeout the caller still owns the resume; net_shutdown() rolls back stopping and net_reinit() resumes. */
    return !__atomic_load_n(&r->servicing, __ATOMIC_ACQUIRE);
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

enum {
    NET_PENDING_QUEUE = 1,
    NET_PENDING_LOSS = 2,
    NET_PENDING_CONSOLE = 4,
};

static unsigned net_interface_pending_flags(net_interface_t *n)
{
    unsigned flags = 0;
    if (net_queue_pending(n) || net_driver_pending(n)) {
        flags |= NET_PENDING_QUEUE;
    }
    if (n->target.mode == NET_MODE_LOG && net_loss_pending(n)) {
        flags |= NET_PENDING_LOSS;
    }
    if (n->target.mode == NET_MODE_CONSOLE && net_console_pending(n)) {
        flags |= NET_PENDING_CONSOLE;
    }
    return flags;
}

static bool net_interface_pending(net_interface_t *n)
{
    return net_interface_pending_flags(n) != 0;
}

uint32_t net_flush(uint32_t timeout_ms)
{
    net_runtime_t *r = runtime();
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&r->suspended, __ATOMIC_ACQUIRE) || !net_runtime_guard_ok(r)) {
        return 0;
    }
    if (timeout_ms > NET_FLUSH_MAX_MS) {
        timeout_ms = NET_FLUSH_MAX_MS;
    }
    uint64_t deadline = net_deadline(net_now(), timeout_ms);
    unsigned max_tries = timeout_ms * (1000 / NET_POLL_INTERVAL_US) + 1;
    /* If the service lock is never acquired, count the interfaces that can
     * still have work instead of claiming the drain succeeded. */
    uint32_t remaining = 0;
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        if (net_interface_state(n) == NET_RUNNING && net_interface_link_up(n) && !n->stopping &&
            net_interface_pending(n)) {
            remaining++;
        }
    }
    for (unsigned tries = 0; tries < max_tries; tries++) {
        if (service_acquire(r)) {
            service(r);
            if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
                service_release(r);
                return 0;
            }
            uint32_t pending = 0;
            bool all_blocked = true;
            uint64_t blocked_until = 0;
            uint64_t now = net_now();
            for (unsigned i = 0; i < r->count; i++) {
                net_interface_t *n = (net_interface_t *)r->interfaces[i];
                /* A down or stopping link cannot drain; do not block shutdown on it. */
                if (net_interface_state(n) != NET_RUNNING || !net_interface_link_up(n) || n->stopping) {
                    continue;
                }
                unsigned flags = net_interface_pending_flags(n);
                if (!flags) {
                    continue;
                }
                pending++;
                /* A queued or dirty console item can be sent as soon as the transmit path allows;
                 * a loss report also waits for its reporting deadline. */
                uint64_t tx_deadline = (flags & (NET_PENDING_QUEUE | NET_PENDING_CONSOLE)) ?
                                       net_send_blocked_until(n) : n->loss_deadline;
                if (net_expired(now, tx_deadline)) {
                    all_blocked = false;
                } else if (!blocked_until || tx_deadline < blocked_until) {
                    blocked_until = tx_deadline;
                }
            }
            remaining = pending;
            service_release(r);
            /* If every pending interface is waiting past the flush deadline, stop instead of spinning out the timeout. */
            if (!pending || (all_blocked && blocked_until > deadline)) {
                return pending;
            }
        }
        if (tries + 1 >= max_tries || net_expired(net_now(), deadline)) {
            return remaining;
        }
        usleep(NET_POLL_INTERVAL_US);
    }
    return remaining;
}

#define NET_SHUTDOWN_FLUSH_MS 250

bool net_shutdown(void)
{
    net_runtime_t *r = runtime();
    if (r) {
        if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
            net_suspend();
            return false;
        }
        (void)net_flush(NET_SHUTDOWN_FLUSH_MS);
        if (__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
            net_suspend();
            return false;
        }
        /* Capture pending work before stopping gates driver_pending(). */
        bool drain_pending[NET_MAX_TARGETS] = {false};
        for (unsigned i = 0; i < r->count; i++) {
            net_interface_t *n = (net_interface_t *)r->interfaces[i];
            drain_pending[i] = net_interface_state(n) == NET_RUNNING && net_interface_pending(n);
            n->stopping = true;
        }
        if (!net_suspend()) {
            /* A poll is still in flight; tearing the driver down now would race with it.
             * Nothing was closed, so make the stack usable again. */
            for (unsigned i = 0; i < r->count; i++) {
                net_interface_t *n = (net_interface_t *)r->interfaces[i];
                n->stopping = false;
            }
            __atomic_store_n(&r->suspended, false, __ATOMIC_RELEASE);
            return false;
        }
        for (unsigned i = 0; i < r->count; i++) {
            net_interface_t *n = (net_interface_t *)r->interfaces[i];
            if (drain_pending[i]) {
                __atomic_store_n(&n->drain_incomplete, true, __ATOMIC_RELAXED);
            }
        }
        for (unsigned i = 0; i < r->count; i++) {
            net_interface_t *n = (net_interface_t *)r->interfaces[i];
            if (n->started) {
                net_stop_started(n);
            } else if (net_interface_state(n) == NET_RUNNING) {
                net_interface_set_state(n, NET_FAILED);
            }
            link_event_reset(n);
        }
    }
    return true;
}

/* WARNING: net_mmio_map() reserves each BAR aperture for the lifetime of
 * the boot and imported iounmap() is a no-op, so real x86 mappings cannot be
 * released or remapped. On real hardware, restarting a driver therefore
 * fails in pci_ioremap() with NET_MMIO_OVERLAP after net_shutdown(). This
 * entry point is currently valid only with hosted MMIO mocks; do not call
 * net_reinit() on real hardware until aperture reuse or unmapping exists. */
bool net_reinit(int cpu)
{
    net_runtime_t *r = runtime();
    if (!r || __atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        /* A guard failure abandons the stack; no shutdown is attempted here,
         * and the runtime arena must not be touched. */
        return false;
    }
    if (!net_shutdown()) {
        /* The shutdown was rolled back; make the stack usable again unless a guard failure abandoned it. */
        if (!__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
            net_resume(cpu);
        }
        return false;
    }
    ipxe_compat_reset();
    const net_config_t *cfg = net_config_get();
    bool ok = true;
    for (unsigned i = 0; i < r->count; i++) {
        net_interface_t *n = (net_interface_t *)r->interfaces[i];
        unsigned target = net_target_index(cfg, &n->target.id);
        /* A quarantined target keeps its previous mmio reason so the status
         * row still explains why the controller was not started. */
        if (target < cfg->count) {
            init_prepare[target] = NET_PREPARE_NONE;
        }
        if (target < cfg->count && net_interface_state(n) != NET_QUARANTINED) {
            init_skip[target] = NET_SKIP_NONE;
            init_start[target] = NET_START_NONE;
            init_mmio[target] = NET_MMIO_OK;
        }
        if (net_interface_state(n) == NET_QUARANTINED) {
            /* A failed stop disabled the controller; do not touch it again. */
            if (target < cfg->count) {
                init_skip[target] = NET_SKIP_START;
            }
            ok = false;
            continue;
        }
        if (!n->driver_base || !net_arena_reset(&n->arena, n->driver_base)) {
            net_interface_set_state(n, NET_FAILED);
            if (target < cfg->count) {
                init_skip[target] = NET_SKIP_ARENA;
            }
            ok = false;
            continue;
        }
        if (!net_interface_reset_state(n)) {
            net_interface_set_state(n, NET_FAILED);
            if (target < cfg->count) {
                init_skip[target] = NET_SKIP_ARENA;
            }
            ok = false;
            continue;
        }
        net_start_result_t started = net_interface_start(r, n, target, true);
        if (started == NET_START_ABORT || started == NET_START_BROKEN) {
            ok = false;
            break;
        }
        if (started != NET_START_OK) {
            ok = false;
        }
    }
    if (!__atomic_load_n(&r->guard_failed, __ATOMIC_ACQUIRE)) {
        net_resume(cpu);
    }
    return ok;
}

void net_screen_dirty(int first_row, int first_col, int last_row, int last_col)
{
    net_runtime_t *r = runtime();
    if (r && net_runtime_guard_ok(r)) {
        for (unsigned i = 0; i < r->count; i++) {
            net_interface_t *n = (net_interface_t *)r->interfaces[i];
            if (net_guard_ok(n)) {
                if (net_interface_state(n) == NET_RUNNING && n->target.mode == NET_MODE_CONSOLE) {
                    net_console_dirty(n, first_row, first_col, last_row, last_col);
                }
            }
        }
    }
}
