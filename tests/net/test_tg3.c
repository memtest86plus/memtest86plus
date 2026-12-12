// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"

void net_link_event_changed(net_interface_t *n, bool up)
{
    if (n) {
        n->link_up = up;
        if (up) {
            net_link_up_reset(n);
        }
    }
}
#include <stdio.h>
#include <string.h>
#include "../../system/net/drivers/tg3/tg3_memtest.c"

static uint32_t regs[0x9000 / 4];
static uint8_t storage[192 * 1024] __attribute__((aligned(4096)));
static uint16_t pci_command;

uint32_t net_read32(uintptr_t a)
{
    unsigned reg = (a - 0x10000) / 4;
    assert(reg < sizeof regs / sizeof regs[0]);
    return regs[reg];
}

void net_write32(uintptr_t a, uint32_t value)
{
    regs[(a - 0x10000) / 4] = value;
}

uint64_t net_now(void)
{
    return 0;
}

void usleep(unsigned usec)
{
    (void)usec;
}

uint8_t pci_config_read8(int b, int d, int f, int r)
{
    (void)b; (void)d; (void)f;
    return r == 4 ? pci_command : 0;
}

uint16_t pci_config_read16(int b, int d, int f, int r)
{
    (void)b; (void)d; (void)f;
    return r == 4 ? pci_command : 0;
}

uint32_t pci_config_read32(int b, int d, int f, int r)
{
    (void)b; (void)d; (void)f;
    return r == 4 ? pci_command : 0;
}

void pci_config_write8(int b, int d, int f, int r, uint8_t v)
{
    (void)b; (void)d; (void)f;
    if (r == 4) pci_command = v;
}

void pci_config_write16(int b, int d, int f, int r, uint16_t v)
{
    (void)b; (void)d; (void)f;
    if (r == 4) pci_command = v;
}

void pci_config_write32(int b, int d, int f, int r, uint32_t v)
{
    (void)b; (void)d; (void)f;
    if (r == 4) pci_command = v;
}

uintptr_t net_mmio_map(const net_bar_t *bar, uint32_t offset, uint32_t size)
{
    (void)bar; (void)offset; (void)size;
    return 0x10000;
}

void net_ethernet_receive(net_interface_t *n, const uint8_t *frame, size_t size)
{
    (void)n; (void)frame; (void)size;
}

static net_interface_t init(void)
{
    memset(regs, 0, sizeof regs);
    memset(storage, 0, sizeof storage);
    pci_command = 0;
    net_interface_t n = {
        .arena = {.physical = 0x100000, .cpu = (uintptr_t)storage, .size = sizeof storage},
        .resources = {
            .controller = {.id = {.bus = 0, .device = 3, .function = 0},
                           .vendor = 0x14e4, .device = 0x1657, .driver = NET_DRIVER_TG3},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x9000, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(tg3_memtest_memory_size(), TG3_MEMORY_BUDGET));
    assert(TG3_MAX_MTU == NET_RX_FRAME_MAX);
    assert(tg3_memtest_match(0x14e4, 0x1657) != NULL);
    assert(tg3_memtest_match(0x14e4, 0x1653) != NULL);
    assert(tg3_memtest_match(0x14e4, 0xffff) == NULL);
    assert(tg3_memtest_match(0x8086, 0x1657) == NULL);

    net_interface_t n = init();
    n.resources.cap_count = 3;
    n.resources.caps[0] = (typeof(n.resources.caps[0])){.kind = 1, .base = 0x40};
    n.resources.caps[1] = (typeof(n.resources.caps[1])){.kind = PCI_CAP_ID_EXP, .base = 0x50};
    n.resources.caps[2] = (typeof(n.resources.caps[2])){.kind = PCI_CAP_ID_PCIX, .base = 0x60};
    struct tg3 caps = {0};
    assert(tg3_set_capabilities(&caps, &n));
    assert(caps.pm_cap == 0x40 && caps.pcie_cap == 0x50);
    memset(&caps, 0, sizeof caps);
    n.resources.caps[0].kind = PCI_CAP_ID_EXP;
    n.resources.caps[1].kind = PCI_CAP_ID_PCIX;
    n.resources.cap_count = 2;
    assert(!tg3_set_capabilities(&caps, &n));

    n.resources.cap_count = 0;
    n.arena.size = 0;
    assert(!tg3_memtest_start(&n));
    assert(tg3_memtest_stop(netdrv_memtest_state(&n)));

    struct tg3_hw_status diag_status = {0};
    struct tg3 diag_nic = {
        .pci_chip_rev_id = 0x11223344,
        .phy_id = 0x55667788,
        .pci_cmd = 0x3456,
        .pci_cacheline_sz = 0x40,
        .phy_addr = 0x12,
        .link_config = {
            .speed = 1000,
            .duplex = DUPLEX_FULL,
            .autoneg = AUTONEG_ENABLE,
            .active_speed = 100,
            .active_duplex = DUPLEX_HALF,
            .active_flowctrl = 3,
        },
        .mac_mode = 0x01010101,
        .mi_mode = 0x02020202,
        .rx_mode = 0x03030303,
        .tx_mode = 0x04040404,
        .grc_mode = 0x05050505,
        .grc_local_ctrl = 0x06060606,
        .dma_rwctrl = 0x07070707,
        .tx_prod = 0x1234,
        .tx_cons = 0x5678,
        .rx_rcb_ptr = 0x2345,
        .hw_status = &diag_status,
        .tx_desc_map = {.phys = 0x1122334455667788ULL},
    };
    diag_status.idx[0].rx_producer = 0x6789;
    net_interface_t diag = {0};
    tg3_diag_snapshot(&diag, &diag_nic);
    assert(diag.diag[0] == 0x11223344);
    assert(diag.diag[1] == 0x55667788);
    assert(diag.diag[2] == 0x12345640);
    assert(diag.diag[3] == ((1000 << 16) | (DUPLEX_FULL << 8) | AUTONEG_ENABLE));
    assert(diag.diag[4] == ((100 << 16) | (DUPLEX_HALF << 8) | 3));
    assert(diag.diag[5] == 0x01010101 && diag.diag[6] == 0x02020202);
    assert(diag.diag[7] == 0x03030303 && diag.diag[8] == 0x04040404);
    assert(diag.diag[9] == 0x05050505 && diag.diag[10] == 0x06060606);
    assert(diag.diag[11] == 0x07070707);
    assert(diag.diag[12] == ((0x5678 << 16) | 0x1234));
    assert(diag.diag[13] == ((0x6789 << 16) | 0x2345));
    assert(diag.diag[14] == 0x55667788 && diag.diag[15] == 0x11223344);

    puts("tg3: re-imported match, capabilities, budget, allocation-failure handling and diagnostics passed");
}
