// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "memory.h"
#include "pci.h"
#include "../../system/pmem.h"
#include <string.h>
#include <stdio.h>

pm_map_t pm_map[MAX_MEM_SEGMENTS];
int pm_map_size;
size_t num_pm_pages;
static uint32_t config[64], masks[6];
static unsigned wrong_write, command_writes;
/* Optional target on bus 2 behind a PCI-to-PCI bridge on bus 1. */
static bool have_bridge;
static uint32_t bridge_config[64];
/* When set, writes to the PMCSR model PME_Status as write-1-to-clear. */
static bool pmcsr_w1c;
/* PCI 2.2 devices hardwire command bit 10 to zero; a device may also refuse
 * to drop the active bits entirely.  Both cases are modelled here. */
static bool command_intx_supported = true;
static bool command_active_stuck;
/* Simulated capability control bits that stay set after a write. */
static uint16_t stuck_reg, stuck_bits;
/* Optional target on bus 2 behind a PCI-to-PCI bridge on bus 1. */
static bool have_bridge;
static uint32_t bridge_config[64];
net_driver_t net_driver_match(uint16_t v, uint16_t d)
{
    (void)v;
    (void)d;
    return NET_DRIVER_NONE;
}
uint32_t pci_config_read32(int b, int d, int f, int r)
{
    if (have_bridge) {
        if (b == 1 && d == 0 && f == 0) {
            return bridge_config[r / 4];
        }
        if (b != 2 || d || f) {
            return 0xffffffff;
        }
    } else if (b || d || f) {
        return 0xffffffff;
    }
    if (r >= 0x10 && r < 0x28 && config[r / 4] == 0xffffffff) {
        return masks[(r - 0x10) / 4];
    }
    return config[r / 4];
}
uint16_t pci_config_read16(int b, int d, int f, int r)
{
    return pci_config_read32(b, d, f, r & ~3) >> ((r & 2) * 8);
}
uint8_t pci_config_read8(int b, int d, int f, int r)
{
    return pci_config_read32(b, d, f, r & ~3) >> ((r & 3) * 8);
}
void pci_config_write32(int b, int d, int f, int r, uint32_t v)
{
    assert(have_bridge ? (b == 2 && !d && !f) : (!b && !d && !f));
    if (r == 4) {
        wrong_write++;
    }
    config[r / 4] = v;
}
void pci_config_write16(int b, int d, int f, int r, uint16_t v)
{
    assert(have_bridge ? (b == 2 && !d && !f) : (!b && !d && !f));
    if (r == 4) {
        command_writes++;
        if (!command_intx_supported) {
            v &= ~0x0400u;
        }
        if (command_active_stuck) {
            v |= 0x0007u;
        }
    }
    if (r == stuck_reg) {
        v |= stuck_bits;
    }
    unsigned shift = (r & 2) * 8;
    if (pmcsr_w1c && r == 0x44) {
        uint32_t old = (config[r / 4] >> shift) & 0xffffu;
        v = (uint16_t)((v & 0x7fffu) | ((v & 0x8000u) ? 0u : (old & 0x8000u)));
    }
    config[r / 4] = (config[r / 4] & ~(0xffffu << shift)) | ((uint32_t)v << shift);
}
void usleep(unsigned usec)
{
    (void)usec;
}
int main(void)
{
    net_controller_t c = {.vendor = 0x8086};
    net_pci_prepare_t r;
    config[0] = 0x100e8086;
    config[1] = 7;
    config[4] = 0x80000000;
    masks[0] = 0xffff0000;
    assert(net_pci_prepare(&c, &r));
    assert(r.reason == NET_PREPARE_NONE);
    assert(r.resources.bar_count == 1 && r.resources.bars[0].size == 65536);
    assert(config[4] == 0x80000000 && (config[1] & 7) == 0);
    command_writes = 0;
    net_pci_release(&r);
    assert(config[1] == 0 && !wrong_write && command_writes == 1);
    config[4] |= 4;
    config[5] = 1;
    masks[0] |= 4;
    masks[1] = 0xffffffff;
    assert(net_pci_prepare(&c, &r));
    assert(r.resources.bars[0].base == UINT64_C(0x180000000));
    net_pci_release(&r);
    config[4] = 0x80000008;
    config[5] = 0;
    masks[0] = 0xfffff100;
    masks[1] = 0;
    assert(!net_pci_prepare(&c, &r));
    assert(config[1] == 0);
    /* A 4 GiB 64-bit BAR has a zero lower mask and a non-zero upper mask. */
    config[4] = 4;
    config[5] = 1;
    masks[0] = 0;
    masks[1] = 0xffffffff;
    assert(net_pci_prepare(&c, &r));
    assert(r.resources.bar_count == 1 &&
           r.resources.bars[0].base == UINT64_C(0x100000000) &&
           r.resources.bars[0].size == UINT64_C(0x100000000));
    net_pci_release(&r);
    /* A genuinely unimplemented 64-bit BAR reads zero in both halves. */
    masks[1] = 0;
    config[5] = 0;
    assert(!net_pci_prepare(&c, &r));
    config[4] = 0x80000000;
    masks[0] = 0xffff0000;
    config[1] |= 0x00100000;
    config[0x34 / 4] = 0x40;
    config[0x40 / 4] = 0x4005;
    assert(!net_pci_prepare(&c, &r)); /* capability cycle */
    assert(config[1] == 0x00100000);

    config[0] = 0x14e41684;
    config[1] = 0x00100000;
    config[4] = 0x80000000;
    for (int i = 5; i < 10; i++) {
        config[i] = 0;
        masks[i - 4] = 0;
    }
    masks[0] = 0xffff0000;
    config[0x34 / 4] = 0x40;
    config[0x40 / 4] = 0x5001;      /* PM, next PCIe at 0x50 */
    config[0x44 / 4] = 0x8000;      /* PME_Status set: W1C must leave it set */
    pmcsr_w1c = true;
    config[0x50 / 4] = 0x6010;      /* PCIe, next MSI at 0x60 */
    config[0x58 / 4] = 0x00000810;  /* RC/no-snoop DevCtl bits */
    config[0x60 / 4] = 0x00077005;  /* MSI, next MSI-X at 0x70; control 0x0007 */
    config[0x70 / 4] = 0x80000011;  /* MSI-X, end of list; control 0x8000 */
    assert(net_pci_prepare(&c, &r));
    assert(r.resources.cap_count == 4);
    assert(config[0x44 / 4] & 0x8000);
    assert(r.resources.caps[0].kind == 1 && r.resources.caps[0].base == 0x40 &&
           r.resources.caps[0].offset == 0x44);
    assert(r.resources.caps[1].kind == 0x10 && r.resources.caps[1].base == 0x50 &&
           r.resources.caps[1].offset == 0x58);
    assert(r.resources.caps[1].control == 0x0810);
    assert(r.resources.caps[2].kind == 5 && r.resources.caps[2].base == 0x60 &&
           r.resources.caps[2].offset == 0x62 && r.resources.caps[2].control == 0x0007);
    assert(r.resources.caps[3].kind == 0x11 && r.resources.caps[3].base == 0x70 &&
           r.resources.caps[3].offset == 0x72 && r.resources.caps[3].control == 0x8000);
    assert(pci_config_read16(0, 0, 0, 0x62) == 0x0006);
    assert(pci_config_read16(0, 0, 0, 0x72) == 0x4000);
    uint32_t identity = config[0];
    net_pci_release(&r);
    assert(config[0] == identity && config[0x50 / 4] == 0x6010 &&
           config[0x58 / 4] == 0x00000810);
    assert(pci_config_read16(0, 0, 0, 0x62) == 0x0006);
    assert(pci_config_read16(0, 0, 0, 0x72) == 0x0000);
    assert(config[0x44 / 4] & 0x8000);

    /* Required capability control bits that cannot be cleared are reported
     * with a distinct prepare sub-reason. */
    stuck_reg = 0x58;
    stuck_bits = 0x0010; /* PCIe relaxed ordering */
    assert(!net_pci_prepare(&c, &r));
    assert(r.reason == NET_PREPARE_CAP_CLEAR);
    stuck_reg = 0;
    stuck_bits = 0;
    assert(config[0x58 / 4] == 0x00000810);

    /* A firmware-set function mask is restored, but the enable bit is not. */
    config[0x70 / 4] = 0xC0000011;
    assert(net_pci_prepare(&c, &r));
    assert(pci_config_read16(0, 0, 0, 0x72) == 0x4000);
    net_pci_release(&r);
    assert(pci_config_read16(0, 0, 0, 0x72) == 0x4000);
    pmcsr_w1c = false;
    /* An ordinary bridge must forward the aperture, while a subtractive
     * bridge forwards it even when its window registers are clear. */
    for (int i = 0; i < 64; i++) {
        bridge_config[i] = 0;
    }
    bridge_config[0] = 0x43841022;  /* AMD SBx00 PCI-to-PCI bridge */
    bridge_config[1] = 0x0007;      /* I/O, memory and bus master decode */
    bridge_config[2] = 0x06040000;  /* class 0x0604, prog-if 0, revision 0 */
    bridge_config[3] = 0x00010000;  /* normal header type 1 at 0x0e */
    bridge_config[6] = 0x00020201;  /* primary 1, secondary 2, subordinate 2 */
    for (int i = 0; i < 64; i++) {
        config[i] = 0;
    }
    for (int i = 0; i < 6; i++) {
        masks[i] = 0;
    }
    config[1] = 7;
    config[4] = 0x80010000;
    masks[0] = 0xffff0000;
    net_controller_t remote = {.id = {.bus = 2, .device = 0, .function = 0}, .vendor = 0x8086};
    have_bridge = true;
    assert(!net_pci_prepare(&remote, &r));
    assert(r.reason == NET_PREPARE_BRIDGE);
    bridge_config[8] = 0x80008000;  /* memory window 0x80000000-0x800fffff */
    assert(net_pci_prepare(&remote, &r));
    net_pci_release(&r);
    bridge_config[6] = 0x00020200;  /* primary bus does not match the bridge */
    assert(!net_pci_prepare(&remote, &r));
    bridge_config[6] = 0x00020201;
    bridge_config[8] = 0;           /* clear window: ordinary bridge rejects */
    assert(!net_pci_prepare(&remote, &r));
    assert(r.reason == NET_PREPARE_BRIDGE);
    bridge_config[2] = 0x06040100;  /* subtractive decode accepts */
    assert(net_pci_prepare(&remote, &r));
    assert(r.resources.bar_count == 1 && r.resources.bars[0].base == 0x80010000);
    net_pci_release(&r);
    have_bridge = false;

    /* Quarantine disables decoding/DMA but keeps INTx masked. */
    config[1] = 0x0007; /* I/O | memory | bus master */
    net_pci_disable(&c.id);
    assert(config[1] == 0x0400);
    pm_map_size = 1;
    pm_map[0] = (pm_map_t){1, 1000};
    num_pm_pages = 999;
    net_memory_restore(); /* No snapshot yet: must leave the map untouched. */
    assert(pm_map_size == 1 && pm_map[0].start == 1 && pm_map[0].end == 1000);
    assert(net_memory_exclude(10 * 4096 + 1, 2 * 4096));
    assert(pm_map_size == 2 && pm_map[0].end == 10 && pm_map[1].start == 13);
    assert(num_pm_pages == 999);
    assert(!net_memory_exclude(UINT64_MAX - 1, 8));
    for (int i = 0; i < MAX_MEM_SEGMENTS; i++) {
        pm_map[i] = (pm_map_t){10 * i + 1, 10 * i + 9};
    }
    pm_map_size = MAX_MEM_SEGMENTS;
    pm_map_t old[MAX_MEM_SEGMENTS];
    memcpy(old, pm_map, sizeof old);
    assert(!net_memory_exclude(3 * 4096, 4096));
    assert(!memcmp(old, pm_map, sizeof old));

    /* Repeated splits of overlapping segments must preserve the unread tail. */
    pm_map_size = 3;
    pm_map[0] = (pm_map_t){1, 100};
    pm_map[1] = (pm_map_t){2, 200};
    pm_map[2] = (pm_map_t){3, 300};
    assert(net_memory_exclude(10 * 4096, 4096));
    assert(pm_map_size == 6 && pm_map[5].start == 11 && pm_map[5].end == 300);

    /* Multi-range exclusion rolls every range back if one of them fails. */
    pm_map_size = 2;
    pm_map[0] = (pm_map_t){1, 100};
    pm_map[1] = (pm_map_t){200, 300};
    uint64_t bases[2] = {10 * 4096, 0};
    uint64_t sizes[2] = {4096, 0};
    assert(!net_memory_exclude_ranges(bases, sizes, 2));
    assert(pm_map_size == 2 && pm_map[0].start == 1 && pm_map[0].end == 100 &&
           pm_map[1].start == 200 && pm_map[1].end == 300);
    bases[1] = 200 * 4096;
    sizes[1] = 4096;
    assert(net_memory_exclude_ranges(bases, sizes, 2));
    assert(pm_map_size == 3);
    /* A successful multi-range exclusion leaves a restorable snapshot. */
    net_memory_restore();
    assert(pm_map_size == 2 && pm_map[0].start == 1 && pm_map[0].end == 100 &&
           pm_map[1].start == 200 && pm_map[1].end == 300);
    /* Command register bit 10 ("Interrupt Disable") is a PCI 2.3 bit.  A
     * PCI 2.2 device hardwires it to zero, so the request is best-effort;
     * the active bits are the ones that must clear before BAR sizing. */
    config[0] = 0x100e8086;
    for (int i = 1; i < 10; i++) {
        config[i] = 0;
    }
    for (int i = 0; i < 6; i++) {
        masks[i] = 0;
    }
    config[1] = 7;
    config[4] = 0x80000000;
    masks[0] = 0xffff0000;
    command_intx_supported = false;
    assert(net_pci_prepare(&c, &r));
    assert(r.resources.bar_count == 1 && r.resources.bars[0].size == 65536);
    assert((config[1] & 7) == 0);
    net_pci_release(&r);
    command_intx_supported = true;

    /* A device that keeps decoding/DMA on cannot be sized safely. */
    config[1] = 7;
    config[4] = 0x80000000;
    masks[0] = 0xffff0000;
    command_active_stuck = true;
    assert(!net_pci_prepare(&c, &r));
    assert(r.reason == NET_PREPARE_COMMAND);
    command_active_stuck = false;

    /* The recorded reason names the first validation that failed. */
    config[1] = 7 | 0x00100000;   /* status: capability list present */
    config[0x34 / 4] = 0x40;      /* capability pointer */
    config[0x40 / 4] = 0x4005;    /* MSI cap whose next pointer loops to itself */
    assert(!net_pci_prepare(&c, &r));
    assert(r.reason == NET_PREPARE_CAPS);
    config[0x34 / 4] = 0;

    config[1] = 7;
    config[4] = 0x80000008;       /* masked size is not a power of two */
    config[5] = 0;
    masks[0] = 0xfffff100;
    assert(!net_pci_prepare(&c, &r));
    assert(r.reason == NET_PREPARE_BAR);

    puts("PCI resources: BAR pairs, malformed masks/capabilities, restoration and transactional RAM exclusion passed");
}
