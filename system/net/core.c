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
#ifndef NET_HOSTED
#include "mmio.h"
#include "time.h"
#include "../../lib/unistd.h"
#endif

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
static int iommu_unit_disable(net_iommu_kind_t kind, uint64_t base, bool *active)
{
    net_bar_t bar = {.base = base, .size = PAGE_SIZE, .index = 0, .prefetch = false};
    uintptr_t cpu = net_mmio_map(&bar, 0, PAGE_SIZE);
    if (!cpu) {
        return 0;
    }
    uint64_t deadline = net_deadline(net_now(), 1000);
    if (kind == NET_IOMMU_INTEL) {
        volatile uint32_t *gcmd = (volatile uint32_t *)(cpu + 0x18);
        volatile uint32_t *gsts = (volatile uint32_t *)(cpu + 0x1c);
        uint32_t cmd = *gcmd;
        if (!(cmd & (UINT32_C(1) << 31))) {
            return 1;
        }
        *active = true;
        *gcmd = cmd & ~(UINT32_C(1) << 31);
        for (unsigned spin = 0; (*gsts & (UINT32_C(1) << 31)) && spin < 100000; spin++) {
            if (net_expired(net_now(), deadline)) {
                break;
            }
            usleep(100);
        }
        return !(*gsts & (UINT32_C(1) << 31));
    }
    else if (kind == NET_IOMMU_AMD) {
        volatile uint64_t *ctrl = (volatile uint64_t *)(cpu + 0x18);
        volatile uint64_t *status = (volatile uint64_t *)(cpu + 0x20);
        uint64_t value = *ctrl;
        if (!(value & 1)) {
            return 1;
        }
        *active = true;
        *ctrl = value & ~UINT64_C(1);
        for (unsigned spin = 0; (*status & 1) && spin < 100000; spin++) {
            if (net_expired(net_now(), deadline)) {
                break;
            }
            usleep(100);
        }
        return !(*status & 1);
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
        bool iommu_excluded = true;
        for (unsigned i = 0; i < iommu_desc.unit_count; i++) {
            if (!net_memory_exclude(iommu_desc.units[i], PAGE_SIZE)) {
                iommu_excluded = false;
                break;
            }
        }
#endif
        heap_init(); /* Before SMP/USB, so no cached allocation is invalidated. */
#ifndef NET_HOSTED
        if (!iommu_excluded) {
            iommu_status = "IOMMU page reservation failed";
            for (unsigned target = 0; target < cfg->count; target++) {
                ready[target] = false;
            }
        } else if (!iommu_apply(&iommu_desc)) {
            /* iommu_apply() normally records the unit-specific reason;
             * keep a status even if a future path returns without one. */
            if (!iommu_status) {
                iommu_status = "IOMMU translation disable failed";
            }
            for (unsigned target = 0; target < cfg->count; target++) {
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
void net_log_record(const char *record, size_t length)
{
    (void)record;
    (void)length;
}
void net_flush(uint32_t timeout_ms)
{
    (void)timeout_ms;
}
