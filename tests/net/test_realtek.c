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

static uint8_t regs[0x6000], storage[128 * 1024] __attribute__((aligned(4096)));
static bool legacy, reset_stuck;
static uint16_t command, phy_regs[32];
static uint32_t ocp_addr, ocp_data;
static bool ocp_write;
static unsigned received, delays;
static uint64_t now_ms;

uint64_t net_now(void)
{
    return now_ms;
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
    } else if (a == 0x10000 + RTL_GPHY_OCP) {
        ocp_addr = ((v & 0x7fffffffu) >> 15) & ~1u;
        ocp_data = v & 0xffffu;
        ocp_write = !!(v & 0x80000000u);
        v = ocp_write ? 0 : (0x80000000u | ocp_data);
    } else if (a == 0x10000 + RTL_OCPDR) {
        v = (v & 0x80000000u) ? 0 : 0x80000000u;
    } else if (a == 0x10000 + RTL_CSIAR) {
        v = (v & RTL_CSIAR_FLAG) ? 0 : RTL_CSIAR_FLAG;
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
    now_ms = 0;
    regs[0] = 2;
    regs[5] = 1;
    regs[RTL_PHYSTATUS] = RTL_PHYSTATUS_LINKSTS;
    ocp_addr = 0;
    ocp_data = 0;
    ocp_write = false;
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

static net_interface_t init_rtl8127(uint32_t xid)
{
    net_interface_t n = init(false);
    n.resources.controller.vendor = 0x10ec;
    n.resources.controller.device = 0x8127;
    n.resources.bars[0].size = RTL_BAR_SIZE_8125;
    net_write32(0x10000 + RTL_TCR, xid);
    regs[RTL_MAC0_BKP + 0] = 2;
    regs[RTL_MAC0_BKP + 1] = 0x11;
    regs[RTL_MAC0_BKP + 2] = 0x22;
    regs[RTL_MAC0_BKP + 3] = 0x33;
    regs[RTL_MAC0_BKP + 4] = 0x44;
    regs[RTL_MAC0_BKP + 5] = 0x55;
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
    assert(realtek_memtest_match(0x10ec, 0x8127) != NULL);
    assert(realtek_memtest_match(0x10ec, 0x0e10) != NULL);
    assert(realtek_memtest_match(0x10ec, 0xffff) == NULL);

    struct pci_device pci_8125 = {.vendor = 0x10ec, .device = 0x8125};
    struct pci_device pci_8126 = {.vendor = 0x10ec, .device = 0x8126};
    struct pci_device pci_8127 = {.vendor = 0x10ec, .device = 0x8127};
    struct pci_device pci_0e10 = {.vendor = 0x10ec, .device = 0x0e10};
    struct pci_device pci_8139 = {.vendor = 0x10ec, .device = 0x8139};
    assert(realtek_bar_size(pci_8125.vendor, pci_8125.device) == RTL_BAR_SIZE_8125);
    assert(realtek_bar_size(pci_8126.vendor, pci_8126.device) == RTL_BAR_SIZE_8125);
    assert(realtek_bar_size(pci_8127.vendor, pci_8127.device) == RTL_BAR_SIZE_8125);
    assert(realtek_bar_size(pci_0e10.vendor, pci_0e10.device) == RTL_BAR_SIZE_8125);
    assert(realtek_bar_size(pci_8139.vendor, pci_8139.device) == RTL_BAR_SIZE);

    memset(regs, 0, sizeof regs);
    struct realtek_nic rtl_ocp = {
        .regs = (void *)0x10000,
        .have_phy_regs = 1,
        .have_ocp = 1,
        .ocp_base = RTL_OCP_STD_PHY_BASE,
    };
    assert(realtek_mii_read(&rtl_ocp, 0x1f) == 0);
    assert(realtek_mii_write(&rtl_ocp, 0x1f, 0x0a44) == 0);
    assert(realtek_mii_read(&rtl_ocp, 0x1f) == 0x0a44);
    assert(realtek_mii_write(&rtl_ocp, 0x11, 0x1234) == 0);
    assert(ocp_addr == 0xa442 && ocp_data == 0x1234 && ocp_write);
    assert(realtek_mii_write(&rtl_ocp, 0x1f, 0) == 0);
    assert(realtek_mii_read(&rtl_ocp, 0x1f) == 0);
    assert(realtek_mii_write(&rtl_ocp, MII_BMCR, 0x1140) == 0);
    assert(ocp_addr == 0xa400 && ocp_write);
    realtek_phy_modify_paged(&rtl_ocp, 0x0a44, 0x11, 0x0000, 0x0800);
    assert(ocp_addr == 0xa442 && ocp_write);
    assert(rtl_ocp.ocp_base == RTL_OCP_STD_PHY_BASE);
    realtek_phy_write_paged(&rtl_ocp, 0x0bf2, 0x14, 0x0187);
    assert(ocp_addr == 0xbf28 && ocp_write);
    assert(rtl_ocp.ocp_base == RTL_OCP_STD_PHY_BASE);
    realtek_phy_param_8168g(&rtl_ocp, 0x8415, 0xff00, 0x9300);
    assert(ocp_addr == 0xa438 && ocp_write);
    assert(rtl_ocp.ocp_base == RTL_OCP_STD_PHY_BASE);
    realtek_phy_param_8125(&rtl_ocp, 0x83b0, 0x0e00, 0x0000);
    assert(ocp_addr == 0xb87e && ocp_write);

    memset(regs, 0, sizeof regs);
    net_write32(0x10000 + RTL_TCR, 0x6c900000);
    struct realtek_nic rtl_8127 = {.regs = (void *)0x10000};
    assert(realtek_detect_8127(&rtl_8127) == 0);
    assert(rtl_8127.mac_ver == 80 && rtl_8127.mcfg == 2);
    net_write32(0x10000 + RTL_TCR, 0x6c800000);
    assert(realtek_detect_8127(&rtl_8127) == 0);
    assert(rtl_8127.mac_ver == 80 && rtl_8127.mcfg == 1);
    net_write32(0x10000 + RTL_TCR, 0x64800000);
    assert(realtek_detect_8127(&rtl_8127) != 0);

    assert(realtek_xid_8169s(0x008) && realtek_xid_8169s(0x040));
    assert(realtek_xid_8169sb(0x100));
    assert(realtek_xid_8169sc(0x180) && realtek_xid_8169sc(0x980));
    assert(!realtek_xid_8169s(0x100) && !realtek_xid_8169sc(0x100));

    memset(regs, 0, sizeof regs);
    struct realtek_nic rtl = {.regs = (void *)0x10000};
    realtek_init_8169(&rtl, 0x980, false, true, true);
    assert(regs[RTL_EARLYTXTHRES] == RTL_EARLYTXTHRES_NO_EARLY);
    assert(net_read32(0x10000 + RTL_MAGIC) == 0x00ffff00u);
    assert(regs[RTL_9346CR] == RTL_9346CR_LOCK);
    realtek_init_8169(&rtl, 0x008, true, false, true);
    assert(net_read16(0x10000 + RTL_CPCR) & RTL_CPCR_ENAPLL);

    net_interface_t n = init(false);
    uint32_t base = n.arena.used;
    net_write32(0x10000 + RTL_MISC, RTL_MISC_RXDV_DIS | 0x12340000u);
    assert(realtek_memtest_start(&n) && (command & 4));
    assert(net_read32(0x10000 + RTL_MISC) == 0x12340000u);
    assert(RTL_RX_MAX_LEN == NET_RX_FRAME_MAX);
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

    memset(n.diag, 0, sizeof n.diag);
    realtek_memtest_diag(&n, netdrv_memtest_state(&n));
    assert(n.diag[0] == 0x00000004);
    assert(n.diag[1] == (0x4300u << 16));
    assert(n.diag[2] == net_read32(0x10000 + RTL_TCR));
    assert(n.diag[3] == net_read32(0x10000 + RTL_RCR));
    assert(n.diag[4] == net_read16(0x10000 + RTL_PHYSTATUS));
    assert(n.diag[10] == ((nic->tx.prod & 0xffff) |
                          ((nic->tx.cons & 0xffff) << 16)));
    assert(n.diag[11] == ((nic->rx.prod & 0xffff) |
                          ((nic->rx.cons & 0xffff) << 16)));
    assert(n.diag[14] == (net_read16(0x10000 + RTL_RMS) |
                          ((uint32_t)net_read16(0x10000 + RTL_CPCR) << 16)));
    assert(n.diag[15] == net_read32(0x10000 + RTL_MISC));
    assert(n.diag[16] == (net_read8(0x10000 + RTL_CR) |
                          ((uint32_t)net_read8(0x10000 + RTL_MSR) << 8) |
                          ((uint32_t)net_read16(0x10000 + RTL_ISR) << 16)));
    assert(n.diag[17] == 0);

    uint8_t frame[60] = {42};
    for (unsigned i = 0; i < RTL_NUM_TX_DESC; i++)
        assert(realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    assert(!realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));

    nic->tx.desc[0].flags = 0;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 1);

#if CONFIG_NET_RX
    /* An incomplete descriptor must remain owned by the next poll. */
    nic->rx.desc[0].length = 0;
    nic->rx.desc[0].flags = 0;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 0 && nic->rx.cons == 0 && nic->rx_iobuf[0]);

    uint8_t *rx_data = nic->rx_iobuf[0]->data;
    rx_data[0] = 42;
    nic->rx.desc[0].length = 64;
    nic->rx.desc[0].flags = RTL_DESC_FS | RTL_DESC_LS;
    net_write16(0x10000 + RTL_ISR, RTL_IRQ_ROK);
    now_ms += NET_RX_POLL_MS;
    net_interface_t relocated = n;
    realtek_memtest_poll(netdrv_memtest_state(&relocated));
    assert(received == 1 && nic->rx.cons == 1 && (nic->rx.desc[0].flags & RTL_DESC_OWN));

    /* Missing frame flags are also incomplete, not a malformed packet. */
    nic->rx.desc[1].length = 64;
    nic->rx.desc[1].flags = 0;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 1 && nic->rx.cons == 1 && nic->rx_iobuf[1]);

    rx_data = nic->rx_iobuf[1]->data;
    rx_data[0] = 42;
    nic->rx.desc[1].flags = RTL_DESC_FS | RTL_DESC_LS;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 2 && nic->rx.cons == 2 && (nic->rx.desc[1].flags & RTL_DESC_OWN));

    /* Too-short, oversized and error descriptors are discarded. */
    nic->rx.desc[2].length = 3;
    nic->rx.desc[2].flags = RTL_DESC_FS | RTL_DESC_LS;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 2 && nic->rx.cons == 3 && (nic->rx.desc[2].flags & RTL_DESC_OWN));

    nic->rx.desc[3].length = RTL_RX_MAX_LEN + 1;
    nic->rx.desc[3].flags = RTL_DESC_FS | RTL_DESC_LS;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 2 && nic->rx.cons == 4 && (nic->rx.desc[3].flags & RTL_DESC_OWN));

    nic->rx.desc[0].length = 64;
    nic->rx.desc[0].flags = RTL_DESC_FS | RTL_DESC_LS | RTL_DESC_RES;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 2 && nic->rx.cons == 5 && (nic->rx.desc[0].flags & RTL_DESC_OWN));

    /* The ring remains usable after malformed descriptors. */
    rx_data = nic->rx_iobuf[1]->data;
    rx_data[0] = 42;
    nic->rx.desc[1].length = 64;
    nic->rx.desc[1].flags = RTL_DESC_FS | RTL_DESC_LS;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(received == 3 && nic->rx.cons == 6 && (nic->rx.desc[1].flags & RTL_DESC_OWN));
#endif

    /* A TX ring that stops making progress is recovered after five seconds. */
    now_ms = 1;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx_stall_armed);
    now_ms += RTL_STALL_TIMEOUT_MS + 1;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->recoveries == 1);
    assert(nic->tx.prod == nic->tx.cons);
#if CONFIG_NET_RX
    assert(nic->rx.prod == RTL_NUM_RX_DESC && nic->rx.cons == 0);
#else
    assert(nic->rx.prod == 0 && nic->rx.cons == 0);
#endif
    assert(nic->have_phy_regs && nic->tppoll == RTL_TPPOLL_8169);
#if CONFIG_NET_RX
    assert((net_read8(0x10000 + RTL_CR) & (RTL_CR_TE | RTL_CR_RE)) ==
           (RTL_CR_TE | RTL_CR_RE));
#else
    assert((net_read8(0x10000 + RTL_CR) & RTL_CR_TE) &&
           !(net_read8(0x10000 + RTL_CR) & RTL_CR_RE));
#endif
    memset(n.diag, 0, sizeof n.diag);
    realtek_memtest_diag(&n, netdrv_memtest_state(&n));
    assert(n.diag[17] == 1);

    /* An idle ring must not trigger another recovery. */
    now_ms += RTL_STALL_TIMEOUT_MS + 1;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->recoveries == 1);

    /* A down link must not trigger recovery, even with pending TX. */
    for (unsigned i = 0; i < RTL_NUM_TX_DESC; i++)
        assert(realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    regs[RTL_PHYSTATUS] = 0;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    now_ms += RTL_STALL_TIMEOUT_MS + 1;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->recoveries == 1);
    regs[RTL_PHYSTATUS] = RTL_PHYSTATUS_LINKSTS;

    /* A controller that stops responding must not be reopened or counted. */
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(!netdrv_memtest_state(&n)->failed);
    for (unsigned i = 0; i < 4; i++)
        regs[RTL_TCR + i] = 0xff;
    now_ms += RTL_STALL_TIMEOUT_MS + 1;
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->recoveries == 1);
    assert(!n.link_up);
    assert(netdrv_memtest_state(&n)->failed);
    regs[RTL_TCR] = 0;
    regs[RTL_TCR + 1] = 0;
    regs[RTL_TCR + 2] = 0;
    regs[RTL_TCR + 3] = 0;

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

    n = init_rtl8127(0x6c900000);
    assert(realtek_memtest_start(&n) && (command & 4));
#if CONFIG_NET_RX
    assert(net_read16(0x10000 + RTL_RMS) ==
           (RTL_RX_MAX_LEN | RTL_RMS_ACCEPT_VLAN));
#else
    assert(!(net_read8(0x10000 + RTL_CR) & RTL_CR_RE));
#endif
    s = netdrv_memtest_state(&n);
    nic = s->netdev->priv;
    assert(nic->mac_ver == 80 && nic->have_ocp && nic->have_phy_regs);
    assert(nic->tppoll == RTL_TPPOLL_8125);
    assert(net_read16(0x10000 + 0x382) == 0x221b);
    assert(net_read32(0x10000 + RTL_RSS_CTRL_8125) == 0);
    assert(net_read16(0x10000 + RTL_Q_NUM_CTRL_8125) == 0);
    assert((net_read16(0x10000 + 0x1880) & 0x0030) == 0);
    memset(n.diag, 0, sizeof n.diag);
    realtek_memtest_diag(&n, netdrv_memtest_state(&n));
    assert(n.diag[0] == 0x00500206);
    assert(n.diag[1] == 0x81270000);
    assert((n.diag[2] & ~RTL_TCR_MXDMA_MASK) == 0x6c900000);
    assert(n.diag[4] == RTL_PHYSTATUS_LINKSTS);
    assert(n.diag[5] == 0x00900001);
    assert(n.diag[6] == (uint32_t)nic->tx.map.phys);
    assert(n.diag[7] == (uint32_t)(nic->tx.map.phys >> 32));
    assert(n.diag[8] == (uint32_t)nic->rx.map.phys);
    assert(n.diag[9] == (uint32_t)(nic->rx.map.phys >> 32));
    assert(n.diag[10] == ((nic->tx.prod & 0xffff) | ((nic->tx.cons & 0xffff) << 16)));
    assert(n.diag[11] == ((nic->rx.prod & 0xffff) | ((nic->rx.cons & 0xffff) << 16)));
    assert(n.diag[12] == ((uint32_t)n.mac[0] | ((uint32_t)n.mac[1] << 8) |
                          ((uint32_t)n.mac[2] << 16) | ((uint32_t)n.mac[3] << 24)));
#if CONFIG_NET_RX
    assert(n.diag[13] == ((uint32_t)n.mac[4] | ((uint32_t)n.mac[5] << 8) |
                          (RTL_NUM_RX_DESC << 16)));
#else
    assert(n.diag[13] == ((uint32_t)n.mac[4] | ((uint32_t)n.mac[5] << 8)));
#endif
    assert(n.diag[14] == (net_read16(0x10000 + RTL_RMS) |
                          ((uint32_t)net_read16(0x10000 + RTL_CPCR) << 16)));
    assert(n.diag[15] == net_read32(0x10000 + RTL_MISC));
    assert(realtek_memtest_stop(netdrv_memtest_state(&n)));

    n = init(true);
    assert(realtek_memtest_start(&n) && (command & 4));
    s = netdrv_memtest_state(&n);
    nic = s->netdev->priv;
    assert(nic->legacy && !nic->tx.desc);

    assert(realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    assert(nic->tx.prod == 1 && nic->tx.cons == 0);

    /* Hardware ownership alone is not transmit completion. */
    uint32_t tsd = net_read32(0x10000 + RTL_TSD(0));
    net_write32(0x10000 + RTL_TSD(0), tsd | 0x2000);
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(!netdrv_memtest_state(&n)->failed);
    assert(nic->tx.cons == 0);

    tsd = net_read32(0x10000 + RTL_TSD(0));
    net_write32(0x10000 + RTL_TSD(0), tsd | RTL_TSD_TOK);
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 1);

    /* Transmit errors also complete the descriptor. */
    assert(realtek_memtest_transmit(netdrv_memtest_state(&n), frame, sizeof frame));
    tsd = net_read32(0x10000 + RTL_TSD(1));
    net_write32(0x10000 + RTL_TSD(1), tsd | RTL_TSD_TUN);
    realtek_memtest_poll(netdrv_memtest_state(&n));
    assert(nic->tx.cons == 2);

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
    puts("Realtek: re-imported match, 8125/8126/8127 bring-up, BAR sizing, OCP paging, budget, C+/legacy setup, TX/RX, relocation and stop passed");
}
