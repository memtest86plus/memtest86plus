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
#include "net_internal.h"
#include "../../system/net/drivers/realtek/realtek_memtest.c"

static uint8_t regs[256], storage[128 * 1024] __attribute__((aligned(4096)));
static bool legacy, reset_stuck;
static uint16_t command, phy_regs[32];
static unsigned received, delays;
static uint64_t now;

uint64_t net_now(void)
{
    return now;
}

uint8_t net_read8(uintptr_t a)
{
    unsigned r = a - 0x10000;
    if (r == RTL_CR && !reset_stuck)
        regs[r] &= ~RTL_CR_RST;
    return regs[r];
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
    regs[a - 0x10000] = v;
}

void net_write16(uintptr_t a, uint16_t v)
{
    unsigned r = a - 0x10000;
    if (legacy && (r == RTL_RMS || r == RTL_CPCR))
        return;
    net_write8(a, v);
    net_write8(a + 1, v >> 8);
    if (r == RTL_CAPR)
        regs[RTL_CR] |= RTL_CR_BUFE;
}

void net_write32(uintptr_t a, uint32_t v)
{
    if (a == 0x10000 + 0x60) {
        unsigned reg = (v >> 16) & 31;
        if (v & 0x80000000u) {
            phy_regs[reg] = v & ~0x8000u;
            v &= ~0x80000000u;
        } else {
            v = 0x80000000u | phy_regs[reg];
        }
    }
    net_write16(a, v);
    net_write16(a + 2, v >> 16);
}

void usleep(unsigned usec)
{
    (void)usec;
    delays++;
}

uint8_t pci_config_read8(int b, int d, int f, int r)
{
    (void)b; (void)d; (void)f;
    return r == 4 ? command : 0;
}

uint16_t pci_config_read16(int b, int d, int f, int r)
{
    (void)b; (void)d; (void)f;
    return r == 4 ? command : 0;
}

uint32_t pci_config_read32(int b, int d, int f, int r)
{
    (void)b; (void)d; (void)f;
    return r == 4 ? command : 0;
}

void pci_config_write8(int b, int d, int f, int r, uint8_t v)
{
    (void)b; (void)d; (void)f;
    if (r == 4) command = v;
}

void pci_config_write16(int b, int d, int f, int r, uint16_t v)
{
    (void)b; (void)d; (void)f;
    if (r == 4) command = v;
}

void pci_config_write32(int b, int d, int f, int r, uint32_t v)
{
    (void)b; (void)d; (void)f;
    if (r == 4) command = v;
}

uintptr_t net_mmio_map(const net_bar_t *bar, uint32_t offset, uint32_t size)
{
    (void)bar; (void)offset; (void)size;
    return 0x10000;
}

void net_ethernet_receive(net_interface_t *n, const uint8_t *data, size_t length)
{
    (void)n;
    assert(data[0] == 42 && length == 60);
    received++;
}

static net_interface_t init(bool is_legacy)
{
    legacy = is_legacy;
    memset(regs, 0, sizeof regs);
    memset(storage, 0, sizeof storage);
    command = 0;
    received = 0;
    delays = 0;
    regs[0] = 2;
    regs[5] = 1;
    regs[RTL_PHYSTATUS] = RTL_PHYSTATUS_LINKSTS;
    net_interface_t n = {
        .arena = {.physical = 0x100000, .cpu = (uintptr_t)storage, .size = sizeof storage},
        .resources = {
            .controller = {.id = {.bus = 0, .device = 3, .function = 0},
                           .vendor = is_legacy ? 0x10ec : 0x1186,
                           .device = is_legacy ? 0x8139 : 0x4300,
                           .driver = NET_DRIVER_REALTEK},
            .bars = {{.base = 0xfebc0000, .size = 0x100, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(realtek_memtest_memory_size(), REALTEK_MEMORY_BUDGET));
    assert(realtek_memtest_match(0x1186, 0x4300) != NULL);
    assert(realtek_memtest_match(0x10ec, 0x8139) != NULL);
    assert(realtek_memtest_match(0x10ec, 0x8168) != NULL);
    assert(realtek_memtest_match(0x10ec, 0x8169) != NULL);
    assert(realtek_memtest_match(0x10ec, 0x8125) != NULL);
    assert(realtek_memtest_match(0x10ec, 0x8126) != NULL);
    assert(realtek_memtest_match(0x10ec, 0xffff) == NULL);

    struct pci_device pci_8125 = {.vendor = 0x10ec, .device = 0x8125};
    struct pci_device pci_8126 = {.vendor = 0x10ec, .device = 0x8126};
    struct pci_device pci_8139 = {.vendor = 0x10ec, .device = 0x8139};
    assert(realtek_bar_size(pci_8125.vendor, pci_8125.device) == RTL_BAR_SIZE_8125);
    assert(realtek_bar_size(pci_8126.vendor, pci_8126.device) == RTL_BAR_SIZE_8125);
    assert(realtek_bar_size(pci_8139.vendor, pci_8139.device) == RTL_BAR_SIZE);

    net_interface_t n = init(false);
    uint32_t base = n.arena.used;
    net_write32(0x10000 + RTL_MISC, RTL_MISC_RXDV_DIS | 0x12340000u);
    assert(realtek_memtest_start(&n) && (command & 4));
    assert(net_read32(0x10000 + RTL_MISC) == 0x12340000u);
#if CONFIG_NET_RX
    assert(net_read16(0x10000 + RTL_RMS) == RTL_RX_MAX_LEN);
    assert(net_read32(0x10000 + RTL_MAR0) == 0);
    assert(net_read32(0x10000 + RTL_MAR4) == 0);
    assert(!(net_read32(0x10000 + RTL_RCR) & RTL_RCR_AAP));
#else
    assert(!(net_read8(0x10000 + RTL_CR) & RTL_CR_RE));
#endif
    realtek_memtest_state_t *s = netdrv_memtest_state(&n);
    struct realtek_nic *nic = s->netdev->priv;
    assert(s->netdev->dma == nic->dma);
    assert(!nic->legacy && nic->have_phy_regs && nic->tppoll == RTL_TPPOLL_8169);

    /* A transient link drop during PHY bring-up must not discard a static
     * neighbour. */
    static const uint8_t static_mac[MAC_ADDR_LEN] = {2, 0, 0, 0, 0, 1};
    n.target.neighbor_static = true;
    memcpy(n.target.neighbor_mac, static_mac, MAC_ADDR_LEN);
    memcpy(n.neighbor, static_mac, MAC_ADDR_LEN);
    n.neighbor_valid = true;
    netdev_link_down(s->netdev);
    assert(n.neighbor_valid && !memcmp(n.neighbor, static_mac, MAC_ADDR_LEN));
    netdev_link_up(s->netdev);
    assert(n.neighbor_valid && !memcmp(n.neighbor, static_mac, MAC_ADDR_LEN));
    /* The receive-path checks below need a dynamically resolved neighbour. */
    n.target.neighbor_static = false;

    uint8_t frame[60] = {42};
    for (unsigned i = 0; i < RTL_NUM_TX_DESC; i++)
        assert(realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    assert(!realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));

    nic->tx.desc[0].flags = 0;
    net_write16(0x10000 + RTL_ISR, RTL_IRQ_TOK);
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 1);

#if CONFIG_NET_RX
    uint8_t *rx_data = nic->rx_iobuf[0]->data;
    rx_data[0] = 42;
    nic->rx.desc[0].length = 64;
    nic->rx.desc[0].flags = RTL_DESC_FS | RTL_DESC_LS;
    net_write16(0x10000 + RTL_ISR, RTL_IRQ_ROK);
    now += NET_RX_POLL_MS;
    net_interface_t relocated = n;
    realtek_memtest_poll(netdrv_memtest_state(&relocated));
    assert(received == 1 && (nic->rx.desc[0].flags & RTL_DESC_OWN));
#endif

    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));
    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));

    assert(net_arena_reset(&n.arena, base));
    assert(realtek_memtest_start(&n));
    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));

    /* A static next-hop MAC bypasses the receive path at runtime. */
    unsigned received_before = received;
    n.target.neighbor_static = true;
    assert(net_arena_reset(&n.arena, base));
    assert(realtek_memtest_start(&n));
    s = netdrv_memtest_state(&n);
    nic = s->netdev->priv;
    assert(!(net_read8(0x10000 + RTL_CR) & RTL_CR_RE));
    assert(nic->rx.desc == NULL);
    assert(nic->rx_iobuf[0] == NULL);
    net_write16(0x10000 + RTL_ISR, RTL_IRQ_ROK);
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == received_before);
    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));
    n.target.neighbor_static = false;

    n = init(true);
    assert(realtek_memtest_start(&n) && (command & 4));
    s = netdrv_memtest_state(&n);
    nic = s->netdev->priv;
    assert(nic->legacy);
    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));

    n = init(false);
    n.arena.size = 0;
    assert(!realtek_memtest_start(&n));
    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));

    net_interface_t unmapped = {.resources.controller.driver = NET_DRIVER_REALTEK};
    uint16_t phy_value = 0;
    assert(!net_phy_read(&unmapped, 0, 0, &phy_value));
    assert(!net_phy_write(&unmapped, 0, 0, 0));
    assert(!net_phy_read(NULL, 0, 0, &phy_value));
    puts("Realtek: re-imported match, 8125/8126 BAR sizing, budget, C+/legacy setup, TX/RX, relocation and stop passed");
}
