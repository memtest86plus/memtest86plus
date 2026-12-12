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
#include "../../system/net/drivers/sky2/sky2_memtest.c"

static uint8_t regs[0x4000];
static uint8_t storage[128 * 1024] __attribute__((aligned(4096)));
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
                           .vendor = 0x11ab, .device = 0x4363, .driver = NET_DRIVER_SKY2},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x4000, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(sky2_memtest_memory_size(), SKY2_MEMORY_BUDGET));
    assert(sky2_memtest_match(0x11ab, 0x4363) != NULL);
    assert(sky2_memtest_match(0x11ab, 0x4364) != NULL);
    assert(sky2_memtest_match(0x11ab, 0xffff) == NULL);
    assert(sky2_memtest_match(0x8086, 0x4363) == NULL);

    uint8_t rx_storage[NET_RX_FRAME_MAX];
    struct io_buffer rx_iob = {
        .head = rx_storage,
        .data = rx_storage,
        .tail = rx_storage,
        .end = rx_storage + NET_RX_FRAME_MAX,
    };
    struct sky2_port len_port = {.rx_data_size = NET_RX_FRAME_MAX};
    assert(!sky2_rx_length_ok(&len_port, NULL, 0));
    assert(sky2_rx_length_ok(&len_port, &rx_iob, NET_RX_FRAME_MAX));
    assert(!sky2_rx_length_ok(&len_port, &rx_iob, NET_RX_FRAME_MAX + 1));
    rx_iob.end = rx_storage + NET_RX_FRAME_MAX - 1;
    assert(!sky2_rx_length_ok(&len_port, &rx_iob, NET_RX_FRAME_MAX));
    assert((((NET_RX_FRAME_MAX + 7) & ~7U) - 8) / sizeof(uint32_t) <= 0x1ff);

    net_interface_t n = init();
    n.arena.size = 0;
    assert(!sky2_memtest_start(&n));
    assert(sky2_memtest_stop(netdrv_memtest_state(&n)));

    struct sky2_hw diag_hw = {0};
    diag_hw.regs = 0x10000;
    diag_hw.flags = SKY2_HW_GIGABIT | SKY2_HW_NEW_LE;
    diag_hw.chip_id = 0x12;
    diag_hw.chip_rev = 0x34;
    diag_hw.pmd_type = 0x56;
    diag_hw.ports = 2;
    diag_hw.st_idx = 0x11223344;
    diag_hw.st_dma = 0x55667788;
    struct tx_ring_info tx_ring[1] = {{.mapaddr = 0x99aabbcc}};
    struct rx_ring_info rx_ring[1] = {{.data_addr = 0xddeeff00}};
    struct sky2_port diag_port = {
        .hw = &diag_hw,
        .port = 0,
        .tx_ring = tx_ring,
        .tx_cons = 0x1234,
        .tx_prod = 0x5678,
        .rx_ring = rx_ring,
        .rx_next = 0x2345,
        .rx_put = 0x6789,
        .rx_data_size = 0x00000400,
        .rx_le_map = 0x01020304,
        .tx_le_map = 0x05060708,
        .advertising = 0x0b0c,
        .speed = SPEED_1000,
        .autoneg = AUTONEG_ENABLE,
        .duplex = DUPLEX_FULL,
        .flow_mode = FC_BOTH,
        .flow_status = FC_RX,
    };
    net_write32(0x10000 + B0_CTST, 0x11223344);
    net_write32(0x10000 + B2_GP_IO, 0x55667788);
    net_interface_t diag = {0};
    sky2_diag_snapshot(&diag, &diag_port);
    assert(diag.diag[0] == 0x12345602);
    assert(diag.diag[1] == (SKY2_HW_GIGABIT | SKY2_HW_NEW_LE));
    assert(diag.diag[2] == ((0x5678 << 16) | 0x1234));
    assert(diag.diag[3] == ((0x6789 << 16) | 0x2345));
    assert(diag.diag[4] == 0x400);
    assert(diag.diag[5] == 0x05060708 && diag.diag[6] == 0x01020304);
    assert(diag.diag[7] == 0x55667788 && diag.diag[8] == 0x11223344);
    assert(diag.diag[9] == ((SPEED_1000 << 16) | (DUPLEX_FULL << 8) | AUTONEG_ENABLE));
    assert(diag.diag[10] == ((FC_BOTH << 8) | FC_RX));
    assert(diag.diag[11] == 0x0b0c);
    assert(diag.diag[12] == 0x99aabbcc && diag.diag[13] == 0xddeeff00);
    assert(diag.diag[14] == 0x11223344 && diag.diag[15] == 0x55667788);

    puts("sky2: re-imported match, budget, allocation-failure handling and diagnostics passed");
}
