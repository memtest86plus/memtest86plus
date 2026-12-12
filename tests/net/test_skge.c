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
#include "../../system/net/drivers/skge/skge_memtest.c"

static uint8_t regs[0x4000];
static uint8_t storage[192 * 1024] __attribute__((aligned(4096)));
static uint16_t pci_command;

uint64_t net_now(void)
{
    static uint64_t now;
    return now++;
}

uint8_t net_read8(uintptr_t a)
{
    unsigned reg = a - 0x10000;
    assert(reg < sizeof regs);
    return regs[reg];
}

uint16_t net_read16(uintptr_t a)
{
    return net_read8(a) | (uint16_t)net_read8(a + 1) << 8;
}

uint32_t net_read32(uintptr_t a)
{
    return net_read16(a) | (uint32_t)net_read16(a + 2) << 16;
}

void net_write8(uintptr_t a, uint8_t v)
{
    unsigned reg = a - 0x10000;
    assert(reg < sizeof regs);
    regs[reg] = v;
}

void net_write16(uintptr_t a, uint16_t v)
{
    net_write8(a, v);
    net_write8(a + 1, v >> 8);
}

void net_write32(uintptr_t a, uint32_t v)
{
    net_write16(a, v);
    net_write16(a + 2, v >> 16);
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
                           .vendor = 0x10b7, .device = 0x1700, .driver = NET_DRIVER_SKGE},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x4000, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(skge_memtest_memory_size(), SKGE_MEMORY_BUDGET));
    assert(RX_BUF_SIZE >= 1518);
    assert(RX_BUF_SIZE > NET_RX_FRAME_MAX);
    assert(RX_BUF_SIZE <= IPXE_COMPAT_IOBUF_SIZE);

    uint8_t rx_storage[RX_BUF_SIZE];
    struct io_buffer rx_iob = {
        .head = rx_storage,
        .data = rx_storage,
        .tail = rx_storage,
        .end = rx_storage + RX_BUF_SIZE,
    };
    assert(!skge_rx_length_ok(NULL, 0));
    assert(skge_rx_length_ok(&rx_iob, 1518));
    assert(skge_rx_length_ok(&rx_iob, RX_BUF_SIZE));
    assert(!skge_rx_length_ok(&rx_iob, RX_BUF_SIZE + 1));
    rx_iob.end = rx_storage + NET_RX_FRAME_MAX;
    assert(skge_rx_length_ok(&rx_iob, NET_RX_FRAME_MAX));
    assert(!skge_rx_length_ok(&rx_iob, NET_RX_FRAME_MAX + 1));

    assert(skge_memtest_match(0x10b7, 0x1700) != NULL);
    assert(skge_memtest_match(0x1737, 0x1064) != NULL);
    assert(skge_memtest_match(0x1737, 0x9999) != NULL);
    assert(skge_memtest_match(0x8086, 0x1700) == NULL);

    net_interface_t n = init();
    n.arena.size = 0;
    assert(!skge_memtest_start(&n));
    assert(skge_memtest_stop(netdrv_memtest_state(&n)));

    struct skge_hw diag_hw = {0};
    diag_hw.regs = 0x10000;
    diag_hw.chip_id = 0x12;
    diag_hw.chip_rev = 0x34;
    diag_hw.copper = 1;
    diag_hw.ports = 2;
    diag_hw.phy_type = 0x56;
    diag_hw.ram_size = 0x00080000;
    diag_hw.ram_offset = 0x00001000;
    diag_hw.phy_addr = 0x0012;
    diag_hw.intr_mask = 0xdeadbeef;
    struct skge_element tx[4] = {{0}};
    struct skge_element rx[4] = {{0}};
    struct skge_port diag_port = {
        .hw = &diag_hw,
        .port = 0,
        .tx_ring = {.start = &tx[0], .to_clean = &tx[1], .to_use = &tx[2]},
        .rx_ring = {.start = &rx[0], .to_clean = &rx[1], .to_use = &rx[3]},
        .flow_control = FLOW_MODE_SYMMETRIC,
        .flow_status = FLOW_STAT_LOC_SEND,
        .autoneg = AUTONEG_ENABLE,
        .duplex = DUPLEX_FULL,
        .speed = SPEED_1000,
        .advertising = 0x01020304,
        .dma = 0x55667788,
    };
    net_write32(0x10000 + B0_CTST, 0x11223344);
    net_write32(0x10000 + B2_GP_IO, 0x55667788);
    net_write8(0x10000 + B2_MAC_CFG, 0x5a);
    net_write32(0x10000 + B0_IMSK, 0x99aabbcc);
    net_write32(0x10000 + SK_REG(0, GMAC_CTRL), 0x01020304);
    net_write8(0x10000 + SK_REG(0, GMAC_IRQ_MSK), 0x3c);
    net_interface_t diag = {0};
    skge_diag_snapshot(&diag, &diag_port);
    assert(diag.diag[0] == 0x12340256);
    assert(diag.diag[1] == (0x01000000 | (0x12 << 8) |
                            (FLOW_MODE_SYMMETRIC << 4) | FLOW_STAT_LOC_SEND));
    assert(diag.diag[2] == 0x00080000 && diag.diag[3] == 0x00001000);
    assert(diag.diag[4] == 0xdeadbeef);
    assert(diag.diag[5] == 0x11223344 && diag.diag[6] == 0x55667788);
    assert(diag.diag[7] == 0x5a);
    assert(diag.diag[8] == ((SPEED_1000 << 16) | (DUPLEX_FULL << 8) | AUTONEG_ENABLE));
    assert(diag.diag[9] == 0x01020304 && diag.diag[10] == 0x55667788);
    assert(diag.diag[11] == (2 | (1 << 16)));
    assert(diag.diag[12] == (3 | (1 << 16)));
    assert(diag.diag[13] == 0x01020304 && diag.diag[14] == 0x3c);
    assert(diag.diag[15] == 0x99aabbcc);

    puts("skge: re-imported match, budget, RX bounds, allocation-failure handling and diagnostics passed");
}
