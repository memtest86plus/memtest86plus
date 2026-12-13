// SPDX-License-Identifier: GPL-2.0-only

#include "net_internal.h"
#include "pci.h"
#include "../pci.h"
#ifndef NET_HOSTED
#include "../../lib/print.h"
#endif

/* Ordered enumeration of all Ethernet controllers, read-only. */
size_t net_pci_discover(net_controller_t *controllers, size_t capacity)
{
    if (!controllers || !capacity) {
        return 0;
    }
    size_t count = 0;
    for (int bus = 0; bus < PCI_MAX_BUS; bus++) {
        for (int dev = 0; dev < PCI_MAX_DEV; dev++) {
            if (count == capacity) {
                return count;
            }
            uint16_t vendor = pci_config_read16(bus, dev, 0, PCI_VID_REG);
            if (vendor == 0xffff || vendor == 0) {
                continue;
            }
            uint8_t header_dev = pci_config_read8(bus, dev, 0, PCI_HEADER_REG);
            int functions = (header_dev & 0x80) ? 8 : 1;
            for (int func = 0; func < functions; func++) {
                /* Stops at capacity and returns the number written. */
                if (count == capacity) {
                    return count;
                }
                if (func != 0) {
                    vendor = pci_config_read16(bus, dev, func, PCI_VID_REG);
                    if (vendor == 0xffff || vendor == 0) {
                        continue;
                    }
                }
                /* Class 0x0200 is the Ethernet controller class; header type bits 0-6 must be zero (normal device). */
                if (pci_config_read16(bus, dev, func, PCI_CLASS_REG) != PCI_CLASS_ETHERNET) {
                    continue;
                }
                uint8_t header_func = func == 0 ? header_dev : pci_config_read8(bus, dev, func, PCI_HEADER_REG);
                if ((header_func & PCI_HEADER_TYPE_MASK) != 0) {
                    continue;
                }
                uint16_t device = pci_config_read16(bus, dev, func, PCI_DID_REG);
                net_driver_t driver = net_driver_match(vendor, device);
                controllers[count] = (net_controller_t){.id = {.bus = bus, .device = dev, .function = func},
                                                        .vendor = vendor,
                                                        .device = device,
                                                        .revision = pci_config_read8(bus, dev, func, PCI_REVISION_REG),
                                                        .driver = driver};
                count++;
            }
        }
    }
    /* Stops at capacity and returns the number written, not the total found. */
    return count;
}

size_t net_pci_select_device(const net_controller_t *controllers, size_t count,
                             unsigned device_index, unsigned function_index,
                             uint32_t used)
{
    if (!controllers || !count || !device_index) {
        return count;
    }
    int last_bus = -1, last_device = -1;
    unsigned group = 0, function = 0;
    for (size_t i = 0; i < count; i++) {
        if (controllers[i].id.bus != last_bus || controllers[i].id.device != last_device) {
            last_bus = controllers[i].id.bus;
            last_device = controllers[i].id.device;
            group++;
            function = 0;
            if (group > device_index) {
                break;
            }
        }
        if (group < device_index) {
            continue;
        }
        if (function == function_index) {
            if (i < NET_MAX_CONTROLLERS && controllers[i].driver != NET_DRIVER_NONE &&
                !(used & (UINT32_C(1) << i))) {
                return i;
            }
            return count;
        }
        function++;
    }
    return count;
}

#include "memory.h"
#include "../heap.h"
#include "../../lib/unistd.h"

#define PCI_CAP_PM 0x01
#define PCI_CAP_MSI 0x05
#define PCI_CAP_PCIE 0x10
#define PCI_CAP_MSIX 0x11

/* Message control bits: MSI Enable, MSI-X Enable and MSI-X Function Mask. */
#define PCI_MSI_CTRL_ENABLE  0x0001
#define PCI_MSIX_CTRL_ENABLE 0x8000
#define PCI_MSIX_CTRL_MASK   0x4000
#define PCI_MSIX_CTRL_SIZE_MASK 0x07ff

/* Power-management and PCIe capability bits used during validation. */
#define PCI_PM_CTRL_PME_STATUS  0x8000
#define PCI_PM_CTRL_STATE_MASK  0x0003
#define PCI_EXP_DEVCTL_RELAXED  0x0010
#define PCI_EXP_DEVCTL_NOSNOOP  0x0800
#define PCI_EXP_DEVSTA          0x0a
#define PCI_EXP_DEVSTA_TP       0x0020
#define PCI_PENDING_WAIT_MS     100

/* Capability-pointer bounds and alignment. */
#define PCI_CAP_PTR_MIN        0x40
#define PCI_CAP_PTR_MAX        0xfc
#define PCI_CAP_PTR_ALIGN_MASK 3

/* PCI-to-PCI bridge registers and window masks. */
#define PCI_BRIDGE_BUSES               0x18
#define PCI_BRIDGE_MEM_BASE            0x20
#define PCI_BRIDGE_PREFETCH            0x24
#define PCI_BRIDGE_PREFETCH_BASE_UPPER 0x28
#define PCI_BRIDGE_PREFETCH_LIMIT_UPPER 0x2c
#define PCI_BRIDGE_WINDOW_ALIGN        0xfff0
#define PCI_BRIDGE_WINDOW_UPPER        0xfff00000
#define PCI_BRIDGE_WINDOW_LOW          0xfffff

#define READ16(c, r) pci_config_read16((c)->id.bus, (c)->id.device, (c)->id.function, (r))
#define READ32(c, r) pci_config_read32((c)->id.bus, (c)->id.device, (c)->id.function, (r))
#define WRITE16(c, r, v) pci_config_write16((c)->id.bus, (c)->id.device, (c)->id.function, (r), (v))
#define WRITE32(c, r, v) pci_config_write32((c)->id.bus, (c)->id.device, (c)->id.function, (r), (v))

void net_pci_disable(const net_identity_t *id)
{
    /* Quarantine only needs INTx masked: MSI and MSI-X were disabled when
     * the controller was claimed and are never re-enabled by the drivers or
     * by net_pci_release(). */
    uint16_t command = pci_config_read16(id->bus, id->device, id->function, PCI_COMMAND_REG);
    pci_config_write16(id->bus, id->device, id->function, PCI_COMMAND_REG, (command & ~PCI_COMMAND_DISABLE_MASK) | PCI_COMMAND_INTX_DISABLE);
    if (!(pci_config_read16(id->bus, id->device, id->function, PCI_COMMAND_REG) & PCI_COMMAND_INTX_DISABLE)) {
#ifndef NET_HOSTED
        printf(NET_STATUS_INTX_ROW, 0, "netconsole: pci:%02x:%02x.%x INTx mask not available", id->bus, id->device, id->function);
#endif
    }
}

void net_pci_release(const net_pci_prepare_t *r)
{
    const net_pci_resources_t *res = &r->resources;
    const net_controller_t *c = &res->controller;
    /* Decode stays off while the BARs and capability state are restored. */
    for (int i = 0; i < NET_PCI_BAR_COUNT; i++) {
        WRITE32(c, PCI_BAR_REG(i), r->original_bar[i]);
    }
    int cap_count = res->cap_count;
    if (cap_count > NET_PCI_STORED_CAPS) {
        cap_count = NET_PCI_STORED_CAPS;
    }
    for (int i = cap_count - 1; i >= 0; i--) {
        uint16_t value = res->caps[i].control;
        if (res->caps[i].kind == PCI_CAP_PM) {
            /* PME_Status is W1C; writing 0 leaves it unchanged. */
            value &= ~PCI_PM_CTRL_PME_STATUS;
        } else if (res->caps[i].kind == PCI_CAP_MSI) {
            /* Never hand back an enabled MSI: the next owner reinitialises
             * the device, and a stale message must not target our memory. */
            value &= ~PCI_MSI_CTRL_ENABLE;
        } else if (res->caps[i].kind == PCI_CAP_MSIX) {
            value &= ~(PCI_MSIX_CTRL_ENABLE | PCI_MSIX_CTRL_SIZE_MASK);
        }
        WRITE16(c, res->caps[i].offset, value);
    }
    /* Decode and MWI stay disabled; only the remaining command bits are restored. */
    WRITE16(c, PCI_COMMAND_REG, res->command & ~PCI_COMMAND_DISABLE_MASK);
}

static __attribute__((noinline))
bool pci_capability_write_verify(const net_controller_t *c, unsigned offset, uint16_t value, uint16_t must_clear, unsigned delay_us)
{
    WRITE16(c, offset, value);
    if (delay_us) {
        usleep(delay_us);
    }
    return !(READ16(c, offset) & must_clear);
}

static void pci_store_capability(net_pci_resources_t *r, unsigned pos, unsigned offset, unsigned kind, uint16_t control)
{
    net_pci_cap_t *cap = &r->caps[r->cap_count++];
    cap->offset = offset;
    cap->base = pos;
    cap->kind = kind;
    cap->control = control;
}

static bool capabilities(net_pci_resources_t *r, uint8_t *failure)
{
    const net_controller_t *c = &r->controller;
    *failure = NET_PREPARE_CAPS;
    if (!(READ16(c, PCI_STATUS_REG) & PCI_STATUS_CAP_LIST)) {
        return true;
    }
    uint8_t pos = pci_config_read8(c->id.bus, c->id.device, c->id.function, PCI_CAP_PTR_REG);
    uint64_t visited = 0;
    for (int n = 0; pos; n++) {
        if (n == NET_PCI_CAP_COUNT || pos < PCI_CAP_PTR_MIN || pos > PCI_CAP_PTR_MAX ||
            (pos & PCI_CAP_PTR_ALIGN_MASK)) {
            return false;
        }
        uint64_t bit = UINT64_C(1) << (pos / 4);
        if (visited & bit) {
            return false;
        }
        visited |= bit;
        uint16_t header = READ16(c, pos);
        unsigned kind = header & 0xff;
        if (kind == PCI_CAP_PM || kind == PCI_CAP_MSI || kind == PCI_CAP_MSIX) {
            /* MSI-X reads a 32-bit table offset at pos+4 and PBA offset at
             * pos+8; both must fit in the 256-byte configuration space. */
            if (kind == PCI_CAP_MSIX && pos > PCI_CAP_PTR_MAX - 8) {
                return false;
            }
            unsigned offset = pos + (kind == PCI_CAP_PM ? 4 : 2);
            if (offset > 0xfe) {
                return false;
            }
            if (r->cap_count == NET_PCI_STORED_CAPS) {
                return false;
            }
            uint16_t control = READ16(c, offset);
            pci_store_capability(r, pos, offset, kind, control);
            uint16_t value;
            uint16_t must_clear;
            unsigned delay = 0;
            if (kind == PCI_CAP_PM) {
                /* D3cold resources are unavailable; D1/D2/D3hot require D0 delay.
                 * PME_Status is W1C, so masking it off writes 0 and leaves the
                 * status bit unchanged while forcing the power state to D0. */
                value = control & ~(PCI_PM_CTRL_PME_STATUS | PCI_PM_CTRL_STATE_MASK);
                must_clear = PCI_PM_CTRL_STATE_MASK;
                if (control & PCI_PM_CTRL_STATE_MASK) {
                    delay = PCI_PM_D0_DELAY_US;
                }
            } else if (kind == PCI_CAP_MSI) {
                /* Polled drivers never service interrupts: keep MSI disabled. */
                value = control & ~PCI_MSI_CTRL_ENABLE;
                must_clear = PCI_MSI_CTRL_ENABLE;
            } else {
                /* Likewise for MSI-X, with every vector masked as well. */
                value = (control | PCI_MSIX_CTRL_MASK) & ~PCI_MSIX_CTRL_ENABLE;
                must_clear = PCI_MSIX_CTRL_ENABLE;
            }
            if (!pci_capability_write_verify(c, offset, value, must_clear, delay)) {
                *failure = NET_PREPARE_CAP_CLEAR;
                return false;
            }
        } else if (kind == PCI_CAP_PCIE) {
            if (pos > 0xe8) {
                return false;
            }
            if (r->cap_count == NET_PCI_STORED_CAPS) {
                return false;
            }
            /* DevCtl bit 4 is relaxed ordering, bit 11 is no-snoop. */
            uint16_t devctl = READ16(c, pos + 8);
            pci_store_capability(r, pos, pos + 8, kind, devctl);
            uint16_t clear = PCI_EXP_DEVCTL_RELAXED | PCI_EXP_DEVCTL_NOSNOOP;
            if (devctl & clear) {
                devctl &= ~clear;
                if (!pci_capability_write_verify(c, pos + 8, devctl, clear, 0)) {
                    *failure = NET_PREPARE_CAP_CLEAR;
                    return false;
                }
            }
            /* Clearing BME does not cancel an already submitted PCIe request.
             * DevSta bit 5 reports pending completions. */
            int waits;
            for (waits = 0; waits < PCI_PENDING_WAIT_MS; waits++) {
                if (!(READ16(c, pos + PCI_EXP_DEVSTA) & PCI_EXP_DEVSTA_TP)) {
                    break;
                }
                usleep(1000);
            }
            if (waits == PCI_PENDING_WAIT_MS) {
                return false;
            }
        }
        pos = header >> 8;
    }
    return true;
}

static bool bridge_forwards(const net_controller_t *c, const net_bar_t *bars, unsigned count)
{
    /* Every enclosing PCI-to-PCI bridge must forward all controller apertures.
     *
     * This scan runs once per prepared target (NET_MAX_TARGETS, currently 4)
     * and costs roughly 8-32 ms per scan.  Caching the bridge list once per
     * boot was considered, but it would add about 0.4-0.8 KiB of BSS and
     * ~0.3 KiB of text to save only three scans (24-96 ms) at the current
     * cap.  Revisit if the prepared-target cap grows to 32, where the saving
     * approaches one second. */
    for (int bus = 0; bus < PCI_MAX_BUS; bus++) {
        for (int dev = 0; dev < PCI_MAX_DEV; dev++) {
            uint16_t vendor = pci_config_read16(bus, dev, 0, PCI_VID_REG);
            if (vendor == 0xffff || vendor == 0) {
                continue;
            }
            int funcs = (pci_config_read8(bus, dev, 0, PCI_HEADER_REG) & 0x80) ? 8 : 1;
            for (int func = 0; func < funcs; func++) {
                /* Class 0x0604 is a PCI-to-PCI bridge. Bus numbers are at
                 * 0x18; memory base/limit at 0x20, prefetchable at 0x24. */
                if (pci_config_read16(bus, dev, func, PCI_CLASS_REG) != PCI_CLASS_PCI_BRIDGE) {
                    continue;
                }
                /* Only a normal PCI-to-PCI bridge header carries the bus and window registers below. */
                if ((pci_config_read8(bus, dev, func, PCI_HEADER_REG) & PCI_HEADER_TYPE_MASK) != 1) {
                    continue;
                }
                uint32_t buses = pci_config_read32(bus, dev, func, PCI_BRIDGE_BUSES);
                unsigned primary = buses & 255;
                unsigned secondary = (buses >> 8) & 255, subordinate = (buses >> 16) & 255;
                if (!secondary || c->id.bus < secondary || c->id.bus > subordinate) {
                    continue;
                }
                if (primary != (unsigned)bus || secondary <= (unsigned)bus || subordinate < secondary) {
                    return false;
                }
                if (!(pci_config_read16(bus, dev, func, PCI_COMMAND_REG) & PCI_COMMAND_MEMORY)) {
                    return false;
                }
                /* A subtractive-decode bridge forwards all memory cycles not
                 * claimed on its primary bus, regardless of its window
                 * registers, so only the hierarchy and decode check apply. */
                if (pci_config_read8(bus, dev, func, PCI_PROGIF_REG) == PCI_PROGIF_SUBTRACTIVE) {
                    continue;
                }
                uint32_t mem = pci_config_read32(bus, dev, func, PCI_BRIDGE_MEM_BASE);
                uint64_t start = (mem & PCI_BRIDGE_WINDOW_ALIGN) << 16;
                uint64_t end = (mem & PCI_BRIDGE_WINDOW_UPPER) | PCI_BRIDGE_WINDOW_LOW;
                /* Decode the prefetchable window at most once per bridge, and
                 * only if a prefetchable BAR is not covered by the memory window. */
                uint64_t prefetch_start = 0, prefetch_end = 0;
                bool prefetch_decoded = false;
                for (unsigned b = 0; b < count; b++) {
                    uint64_t last = bars[b].base + bars[b].size - 1;
                    bool forwarded = start <= end && bars[b].base >= start && last <= end;
                    if (!forwarded && bars[b].prefetch) {
                        if (!prefetch_decoded) {
                            uint32_t prefetch = pci_config_read32(bus, dev, func, PCI_BRIDGE_PREFETCH);
                            prefetch_start = (prefetch & PCI_BRIDGE_WINDOW_ALIGN) << 16;
                            prefetch_end = (prefetch & PCI_BRIDGE_WINDOW_UPPER) | PCI_BRIDGE_WINDOW_LOW;
                            if ((prefetch & 15) == 1 && ((prefetch >> 16) & 15) == 1) {
                                prefetch_start |= (uint64_t)pci_config_read32(bus, dev, func, PCI_BRIDGE_PREFETCH_BASE_UPPER) << 32;
                                prefetch_end |= (uint64_t)pci_config_read32(bus, dev, func, PCI_BRIDGE_PREFETCH_LIMIT_UPPER) << 32;
                            } else if ((prefetch & 15) || ((prefetch >> 16) & 15)) {
                                return false;
                            }
                            prefetch_decoded = true;
                        }
                        forwarded = prefetch_start <= prefetch_end && bars[b].base >= prefetch_start && last <= prefetch_end;
                    }
                    if (!forwarded) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

/* Size one memory BAR pair and restore the original BAR value(s).  Returns
 * false on a malformed mask or invalid base; a true return with *size_out == 0
 * means the BAR is unimplemented and should be skipped. */
static bool pci_size_bar(const net_controller_t *c,
                         const uint32_t original_bar[NET_PCI_BAR_COUNT],
                         int index, unsigned type,
                         uint64_t *base_out, uint64_t *size_out)
{
    uint32_t original = original_bar[index];
    WRITE32(c, PCI_BAR_REG(index), UINT32_MAX);
    if (type == PCI_BAR_TYPE_64) {
        WRITE32(c, PCI_BAR_REG(index + 1), UINT32_MAX);
    }
    uint64_t mask = READ32(c, PCI_BAR_REG(index)) & PCI_BAR_ALIGN_MASK;
    uint64_t base = original & PCI_BAR_ALIGN_MASK;
    if (type == PCI_BAR_TYPE_64) {
        uint64_t upper_mask = (uint64_t)READ32(c, PCI_BAR_REG(index + 1)) << 32;
        base |= (uint64_t)original_bar[index + 1] << 32;
        WRITE32(c, PCI_BAR_REG(index + 1), original_bar[index + 1]);
        mask |= upper_mask;
    } else if (mask) {
        mask |= PCI_BAR_UPPER_MASK;
    }
    WRITE32(c, PCI_BAR_REG(index), original);
    if (!mask) {
        *base_out = 0;
        *size_out = 0;
        return true;
    }
    uint64_t size = ~mask + 1;
    if (!size || (size & (size - 1)) || size < 16 || !base ||
        (base & (size - 1)) || size - 1 > UINT64_MAX - base ||
        base + size - 1 > UINTPTR_MAX) {
        return false;
    }
    *base_out = base;
    *size_out = size;
    return true;
}

bool net_pci_prepare(const net_controller_t *c, net_pci_prepare_t *r)
{
    net_pci_resources_t *res = &r->resources;
    *res = (net_pci_resources_t){.controller = *c, .command = READ16(c, PCI_COMMAND_REG)};
    for (int i = 0; i < NET_PCI_BAR_COUNT; i++) {
        r->original_bar[i] = READ32(c, PCI_BAR_REG(i));
    }
    /* Disable DMA, decoding, INTx, and MWI before destructive BAR sizing. */
    WRITE16(c, PCI_COMMAND_REG, (res->command & ~PCI_COMMAND_DISABLE_MASK) | PCI_COMMAND_INTX_DISABLE);
    r->reason = NET_PREPARE_COMMAND;
    uint16_t command = READ16(c, PCI_COMMAND_REG);
    if (command & PCI_COMMAND_ACTIVE_MASK) {
        goto fail;
    }
    /* "Interrupt Disable" is a PCI 2.3 bit; older devices must hardwire it
     * to zero (RTL8169S), so its readback cannot gate claiming the device.
     * The active bits above are the ones that matter: no decode, no DMA. */
    uint8_t cap_failure = NET_PREPARE_CAPS;
    r->reason = NET_PREPARE_CAPS;
    if (!capabilities(res, &cap_failure)) {
        r->reason = cap_failure;
        goto fail;
    }
    r->reason = NET_PREPARE_BAR;
    for (int i = 0; i < NET_PCI_BAR_COUNT; i++) {
        uint32_t original = r->original_bar[i];
        if (original & 1) {
            continue; /* Optional PIO aperture; drivers use MMIO. */
        }
        /* BAR type bit 0 selects I/O; bits 1-2 are 0 for 32-bit, 2 for 64-bit. */
        unsigned type = (original >> 1) & PCI_BAR_TYPE_MASK;
        if (type != 0 && type != PCI_BAR_TYPE_64) {
            goto fail;
        }
        if (type == PCI_BAR_TYPE_64 && i == NET_PCI_BAR_COUNT - 1) {
            goto fail;
        }
        uint64_t base, size;
        if (!pci_size_bar(c, r->original_bar, i, type, &base, &size)) {
            goto fail;
        }
        if (!size) {
            if (type == PCI_BAR_TYPE_64) {
                i++;
            }
            continue;
        }
        net_bar_t bar = {base, size, i, (original & 8) != 0};
        for (int j = 0; j < res->bar_count; j++) {
            const net_bar_t *other = &res->bars[j];
            /* Compare relative offsets so either base + size can reach the
             * top of the address space without wrapping in the overlap test. */
            if (base < other->base ? other->base - base < size : base - other->base < other->size) {
                goto fail;
            }
        }
        res->bars[res->bar_count++] = bar;
        if (type == PCI_BAR_TYPE_64) {
            i++;
        }
    }
    if (!res->bar_count) {
        goto fail;
    }
    r->reason = NET_PREPARE_BRIDGE;
    if (!bridge_forwards(c, res->bars, res->bar_count)) {
        goto fail;
    }
    r->reason = NET_PREPARE_NONE;
    return true;
fail:
    net_pci_release(r);
    return false;
}
