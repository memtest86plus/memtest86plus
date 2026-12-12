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
#include "../../system/net/drivers/intelx/intelx_memtest.c"

static uint32_t regs[INTEL_BAR_SIZE / 4];
static uint8_t storage[128 * 1024] __attribute__((aligned(4096)));
static unsigned received, delays;
static uint16_t pci_command;

uint64_t net_now(void)
{
    static uint64_t now;
    return now++;
}
static bool reset_stuck;

uint32_t net_read32(uintptr_t a)
{
    unsigned reg = (a - 0x20000) / 4;
    assert(reg < sizeof regs / sizeof regs[0]);
    if ((reg * 4 == INTELX_CTRL) && !reset_stuck)
        regs[reg] &= ~(INTELX_CTRL_RST | INTELX_CTRL_LRST);
    return regs[reg];
}

void net_write32(uintptr_t a, uint32_t value)
{
    regs[(a - 0x20000) / 4] = value;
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
    return 0x20000;
}

void net_ethernet_receive(net_interface_t *n, const uint8_t *frame, size_t size)
{
    (void)n;
    assert(frame[0] == 42 && size == 60);
    received++;
}

static net_interface_t init(void)
{
    memset(regs, 0, sizeof regs);
    memset(storage, 0, sizeof storage);
    pci_command = 0;
    reset_stuck = false;
    received = 0;
    delays = 0;
    regs[INTELX_RAL0 / 4] = 0x03020102;
    regs[INTELX_RAH0 / 4] = 0x80000504;
    regs[INTELX_LINKS / 4] = INTELX_LINKS_UP;

    net_interface_t n = {
        .arena = {.physical = 0x200000, .cpu = (uintptr_t)storage, .size = sizeof storage},
        .resources = {
            .controller = {.id = {.bus = 0, .device = 3, .function = 0},
                           .vendor = 0x8086, .device = 0x10fb, .driver = NET_DRIVER_INTELX},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x20000, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(intelx_memtest_memory_size(), INTELX_MEMORY_BUDGET));
    assert(intelx_memtest_match(0x8086, 0x10fb) != NULL);
    assert(intelx_memtest_match(0x8086, 0x1563) != NULL);
    assert(intelx_memtest_match(0x8086, 0xffff) == NULL);
    assert(intelx_memtest_match(0x14e4, 0x10fb) == NULL);

    net_interface_t n = init();
    assert(intelx_memtest_start(&n) && (pci_command & 4));
#if CONFIG_NET_RX
    assert((regs[INTELX_MAXFRS / 4] & INTELX_MAXFRS_MFS_MASK) ==
           INTELX_MAXFRS_MFS(NET_RX_FRAME_MAX));
    assert((regs[INTELX_SRRCTL / 4] & INTELX_SRRCTL_BSIZE_MASK) ==
           INTELX_SRRCTL_BSIZE_DEFAULT);
    assert(INTEL_RX_MAX_LEN >= 1024);
    assert(INTELX_SRRCTL_BSIZE_DEFAULT == INTELX_SRRCTL_BSIZE(1));
    assert((regs[INTELX_SRRCTL / 4] & INTELX_SRRCTL_BSIZE_MASK) ==
           INTELX_SRRCTL_BSIZE(1));
    assert(regs[INTELX_FCTRL / 4] & INTELX_FCTRL_BAM);
    assert(!(regs[INTELX_FCTRL / 4] & (INTELX_FCTRL_UPE | INTELX_FCTRL_MPE)));
#else
    assert(!(regs[INTELX_RXCTRL / 4] & INTELX_RXCTRL_RXEN));
#endif
    intelx_memtest_state_t *s = netdrv_memtest_state(&n);
    struct intel_nic *nic = s->netdev->priv;
    assert(nic->tx.len == INTEL_NUM_TX_DESC * sizeof(struct intel_descriptor));
    assert(nic->rx.len == INTEL_NUM_RX_DESC * sizeof(struct intel_descriptor));
    assert(!nic->tx.advanced && !nic->rx.advanced);
#if !CONFIG_NET_RX
    assert(!nic->rx.desc);
#endif

    regs[INTELX_CTRL / 4] = 0x12345670;
    regs[INTELX_LINKS / 4] = INTELX_LINKS_UP | 0x00001234;
    regs[INTELX_RXCTRL / 4] = 0x00000011;
    regs[INTELX_DMATXCTL / 4] = 0x00000012;
    regs[INTELX_FCTRL / 4] = 0x00000013;
    regs[(nic->rx.reg + INTEL_xDH) / 4] = 0x00000014;
    regs[(nic->rx.reg + INTEL_xDT) / 4] = 0x00000015;
    regs[(nic->tx.reg + INTEL_xDH) / 4] = 0x00000016;
    regs[(nic->tx.reg + INTEL_xDT) / 4] = 0x00000017;
    intelx_memtest_diag(&n, netdrv_memtest_state(&n));
    assert(n.diag[0] == 0x12345670);
    assert(n.diag[1] == (INTELX_LINKS_UP | 0x00001234));
    assert(n.diag[2] == 0x00000011);
    assert(n.diag[3] == 0x00000012);
    assert(n.diag[4] == 0x00000013);
    assert(n.diag[5] == 0x00000014);
    assert(n.diag[6] == 0x00000015);
    assert(n.diag[7] == 0x00000016);
    assert(n.diag[8] == 0x00000017);
    assert(n.diag[9] == (uint32_t)nic->rx.map.phys);
    assert(n.diag[10] == (uint32_t)(nic->rx.map.phys >> 32));
    assert(n.diag[11] == (uint32_t)nic->tx.map.phys);
    assert(n.diag[12] == (uint32_t)(nic->tx.map.phys >> 32));
    assert(n.diag[13] == ((uint32_t)(nic->rx.prod & 0xffff) | ((uint32_t)(nic->rx.cons & 0xffff) << 16)));
    assert(n.diag[14] == ((uint32_t)(nic->tx.prod & 0xffff) | ((uint32_t)(nic->tx.cons & 0xffff) << 16)));
    assert(n.diag[15] == ((uint32_t)(nic->flags & 0xffff) | ((uint32_t)(nic->port & 0xffff) << 16)));

    uint8_t frame[60] = {42};
    assert(intelx_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    assert(nic->tx.desc[0].std.length == sizeof frame);
    nic->tx.desc[0].std.status = INTEL_DESC_STATUS_DD;
    intelx_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 1);

#if CONFIG_NET_RX
    uint8_t *rx_data = nic->rx_iobuf[0]->data;
    rx_data[0] = 42;
    nic->rx.desc[0].std.length = 60;
    nic->rx.desc[0].std.status = INTEL_DESC_STATUS_DD | INTEL_DESC_STATUS_EOP;
    net_interface_t relocated = n;
    intelx_memtest_poll(netdrv_memtest_state(&relocated));
    assert(received == 1 && nic->rx.cons == 1);
#endif

    assert(intelx_memtest_stop(netdrv_memtest_state(&n)));
    assert(intelx_memtest_stop(netdrv_memtest_state(&n)));

    n = init();
    n.arena.size = 0;
    assert(!intelx_memtest_start(&n));
    assert(intelx_memtest_stop(netdrv_memtest_state(&n)));

    puts("Intelx: re-imported match, budget, standard rings, TX/RX, relocation and stop passed");
}
