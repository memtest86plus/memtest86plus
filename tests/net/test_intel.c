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
#include "../../system/net/drivers/intel/intel_memtest.c"

static uint32_t regs[0x6000 / 4];
static uint8_t storage[256 * 1024] __attribute__((aligned(4096)));
static unsigned received, delays;
static uint16_t pci_command;

uint64_t net_now(void)
{
    static uint64_t now;
    return now++;
}

uint32_t net_read32(uintptr_t a)
{
    unsigned reg = (a - 0x10000) / 4;
    assert(reg < sizeof regs / sizeof regs[0]);
    return regs[reg];
}

void net_write32(uintptr_t a, uint32_t value)
{
    unsigned reg = (a - 0x10000) / 4;
    assert(reg < sizeof regs / sizeof regs[0]);
    regs[reg] = value;
}

void usleep(unsigned usec)
{
    (void)usec;
    delays++;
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
    (void)n;
    assert(frame[0] == 42 && size == 60);
    received++;
}

static net_interface_t init(uint16_t device)
{
    memset(regs, 0, sizeof regs);
    memset(storage, 0, sizeof storage);
    pci_command = 0;
    received = 0;
    delays = 0;
    regs[INTEL_RAL0 / 4] = 0x03020102;
    regs[INTEL_RAH0 / 4] = 0x80000504;
    regs[INTEL_STATUS / 4] = INTEL_STATUS_LU;

    net_interface_t n = {
        .arena = {.physical = 0x100000, .cpu = (uintptr_t)storage, .size = sizeof storage},
        .resources = {
            .controller = {.id = {.bus = 0, .device = 3, .function = 0},
                           .vendor = 0x8086, .device = device, .driver = NET_DRIVER_INTEL},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x20000, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(intel_memtest_memory_size(), INTEL_MEMORY_BUDGET));
    assert(intel_memtest_match(0x8086, 0x100e) != NULL);
    assert(intel_memtest_match(0x8086, 0x10d3) != NULL);
    assert(intel_memtest_match(0x8086, 0x10c9) != NULL);
    assert(intel_memtest_match(0x8086, 0xffff) == NULL);

    net_interface_t n = init(0x10d3);
    assert(intel_memtest_start(&n) && (pci_command & 4));
    assert(INTEL_RX_MAX_LEN == INTEL_RX_BSIZE);
    assert(INTEL_RX_MAX_LEN >= NET_RX_FRAME_MAX);
#if CONFIG_NET_RX
    assert(regs[INTEL_RCTL / 4] & INTEL_RCTL_EN);
    assert(!(regs[INTEL_RCTL / 4] & (INTEL_RCTL_UPE | INTEL_RCTL_MPE)));
    assert((regs[INTEL_RCTL / 4] & INTEL_RCTL_BSIZE_BSEX_MASK) ==
           INTEL_RCTL_BSIZE_1024);
#else
    assert(!(regs[INTEL_RCTL / 4] & INTEL_RCTL_EN));
#endif
    assert(n.link_up);
    assert(n.mac[0] == 0x02 && n.mac[5] == 0x05);
    intel_memtest_state_t *s = netdrv_memtest_state(&n);
    n.arp_retries = 3;
    n.arp_deadline = 1;
    net_tx_deadline_store(&n, 1);
    netdev_link_down(s->netdev);
    assert(!n.link_up);
    netdev_link_up(s->netdev);
    assert(n.link_up && !n.arp_retries && !n.arp_deadline && !net_tx_deadline_load(&n));
    struct intel_nic *nic = s->netdev->priv;
    assert(nic->tx.len == INTEL_NUM_TX_DESC * sizeof(struct intel_descriptor));
    assert(nic->rx.len == INTEL_NUM_RX_DESC * sizeof(struct intel_descriptor));
    assert(!nic->tx.advanced && !nic->rx.advanced);
#if !CONFIG_NET_RX
    assert(!nic->rx.desc);
#endif

    uint8_t rx_storage[INTEL_RX_MAX_LEN];
    struct io_buffer rx_iob = {
        .head = rx_storage,
        .data = rx_storage,
        .tail = rx_storage,
        .end = rx_storage + INTEL_RX_MAX_LEN,
    };
    assert(!intel_rx_length_ok(NULL, 0));
    assert(intel_rx_length_ok(&rx_iob, INTEL_RX_MAX_LEN));
    assert(!intel_rx_length_ok(&rx_iob, INTEL_RX_MAX_LEN + 1));
    rx_iob.end = rx_storage + INTEL_RX_MAX_LEN - 1;
    assert(!intel_rx_length_ok(&rx_iob, INTEL_RX_MAX_LEN));

    uint8_t frame[60] = {42};
    assert(intel_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    frame[0] = 99;
    assert(nic->tx.desc[0].std.length == sizeof frame);
    nic->tx.desc[0].std.status = INTEL_DESC_STATUS_DD;
    intel_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 1);

#if CONFIG_NET_RX
    uint8_t *rx_data = nic->rx_iobuf[0]->data;
    rx_data[0] = 42;
    nic->rx.desc[0].std.length = 60;
    nic->rx.desc[0].std.status = INTEL_DESC_STATUS_DD | INTEL_DESC_STATUS_EOP;
    net_interface_t relocated = n;
    intel_memtest_poll(netdrv_memtest_state(&relocated));
    assert(received == 1 && nic->rx.cons == 1);

    ((uint8_t *)nic->rx_iobuf[1]->data)[0] = 99;
    nic->rx.desc[1].std.length = INTEL_RX_MAX_LEN + 1;
    nic->rx.desc[1].std.status = INTEL_DESC_STATUS_DD | INTEL_DESC_STATUS_EOP;
    intel_memtest_poll(netdrv_memtest_state(&relocated));
    assert(received == 1 && nic->rx.cons == 2);
#endif
    regs[INTEL_CTRL / 4] = 0x11111111;
    regs[INTEL_STATUS / 4] = 0x22222222;
    regs[INTEL_RCTL / 4] = 0x33333333;
    regs[INTEL_TCTL / 4] = 0x44444444;
    regs[(INTEL_RD + INTEL_xDH) / 4] = 0x00000015;
    regs[(INTEL_RD + INTEL_xDT) / 4] = 0x00000016;
    regs[(INTEL_TD + INTEL_xDH) / 4] = 0x00000017;
    regs[(INTEL_TD + INTEL_xDT) / 4] = 0x00000018;
    regs[(INTEL_RD + INTEL_xDCTL) / 4] = 0x0000a5a5;
    regs[(INTEL_TD + INTEL_xDCTL) / 4] = 0x00005a5a;
    nic->rx.prod = 0x1234;
    nic->rx.cons = 0x5678;
    nic->tx.prod = 0x9abc;
    nic->tx.cons = 0xdef0;
    memset(n.diag, 0, sizeof n.diag);
    intel_memtest_diag(&n, netdrv_memtest_state(&n));
    assert(n.diag[0] == ((nic->flags & 0xffff) | ((nic->port & 0xffff) << 16)));
    assert(n.diag[1] == 0x11111111 && n.diag[2] == 0x22222222);
    assert(n.diag[3] == 0x33333333 && n.diag[4] == 0x44444444);
    assert(n.diag[5] == 0x15 && n.diag[6] == 0x16);
    assert(n.diag[7] == 0x17 && n.diag[8] == 0x18);
    assert(n.diag[9] == (uint32_t)nic->rx.map.phys);
    assert(n.diag[10] == (uint32_t)(nic->rx.map.phys >> 32));
    assert(n.diag[11] == (uint32_t)nic->tx.map.phys);
    assert(n.diag[12] == (uint32_t)(nic->tx.map.phys >> 32));
    assert(n.diag[13] == (0x1234 | (0x5678 << 16)));
    assert(n.diag[14] == (0x9abc | ((uint32_t)0xdef0 << 16)));
    assert(n.diag[15] == (0xa5a5 | (0x5a5a << 16)));

    assert(intel_memtest_stop(netdrv_memtest_state(&n)));
    assert(intel_memtest_stop(netdrv_memtest_state(&n)));

    /* A static next-hop MAC bypasses the receive path at runtime. */
    n = init(0x10d3);
    n.target.neighbor_static = true;
    assert(intel_memtest_start(&n));
    assert(!(regs[INTEL_RCTL / 4] & INTEL_RCTL_EN));
    s = netdrv_memtest_state(&n);
    nic = s->netdev->priv;
    assert(nic->rx.len == INTEL_NUM_RX_DESC * sizeof(struct intel_descriptor));
    assert(!nic->rx.desc);
    uint8_t static_frame[60] = {42};
    assert(intel_memtest_transmit(netdrv_memtest_state(&n), static_frame, sizeof static_frame));
    intel_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 0);
    assert(intel_memtest_stop(netdrv_memtest_state(&n)));

    n = init(0x10c9);
    assert(intel_memtest_start(&n));
    assert(regs[INTEL_MDIC / 4] & INTEL_MDIC_OP_WRITE);
    assert((regs[INTEL_MDIC / 4] & INTEL_MDIC_PHY(0x1f)) == INTEL_MDIC_PHY(1));
    s = netdrv_memtest_state(&n);
    nic = s->netdev->priv;
    assert(nic->tx.advanced && nic->rx.advanced);
    assert(intel_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    assert(nic->tx.desc[0].std.length == sizeof frame);
    assert(nic->tx.desc[0].std.flags == INTEL_DESC_FL_DTYP_DATA);
    assert((nic->tx.desc[0].std.command & (INTEL_DESC_CMD_DEXT | INTEL_DESC_CMD_EOP)) ==
           (INTEL_DESC_CMD_DEXT | INTEL_DESC_CMD_EOP));
    assert(nic->tx.desc[0].std.status == INTEL_DESC_STATUS_PAYLEN(sizeof frame));
    nic->tx.desc[0].std.status = INTEL_DESC_STATUS_DD;
    intel_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 1);

#if CONFIG_NET_RX
    rx_data = nic->rx_iobuf[0]->data;
    rx_data[0] = 42;
    nic->rx.desc[0].rx_adv.length = 60;
    nic->rx.desc[0].rx_adv.status = INTEL_DESC_STATUS_DD | INTEL_DESC_STATUS_EOP;
    intel_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 1 && nic->rx.cons == 1);
#endif
    assert(intel_memtest_stop(netdrv_memtest_state(&n)));

    n = init(0x10d3);
    n.arena.size = 0;
    assert(!intel_memtest_start(&n));
    assert(intel_memtest_stop(netdrv_memtest_state(&n)));

    puts("Intel: re-imported match, budget, legacy/advanced rings, TX/RX, relocation, stop, allocation-failure handling and diagnostics passed");
}
