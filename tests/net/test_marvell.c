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
#include "../../system/net/drivers/marvell/marvell_memtest.c"

static uint8_t regs[0x40000];
static uint8_t storage[128 * 1024] __attribute__((aligned(4096)));
static uint8_t compat_storage[128 * 1024] __attribute__((aligned(4096)));
static uint8_t tx_descs[ATL_RING_SIZE * sizeof(struct atl_desc_tx)] __attribute__((aligned(4096)));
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

static net_interface_t init(uint16_t device)
{
    memset(regs, 0, sizeof regs);
    memset(storage, 0, sizeof storage);
    pci_command = 0;
    net_interface_t n = {
        .arena = {.physical = 0x100000, .cpu = (uintptr_t)storage, .size = sizeof storage},
        .resources = {
            .controller = {.id = {.bus = 0, .device = 3, .function = 0},
                           .vendor = 0x1d6a, .device = device, .driver = NET_DRIVER_MARVELL},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x40000, .index = 0}},
            .bar_count = 1}};
    return n;
}

int main(void)
{
    assert(TEST_BUDGET_FITS(marvell_memtest_memory_size(), MARVELL_MEMORY_BUDGET));
    assert(ATL_RX_MAX_LEN >= NET_RX_FRAME_MAX);
    assert(ATL_RX_MAX_LEN / 1024U == 1);
    assert((ATL_RX_MAX_LEN % 1024U) == 0);

    uint8_t rx_storage[ATL_RX_MAX_LEN];
    struct io_buffer rx_iob = {
        .head = rx_storage,
        .data = rx_storage,
        .tail = rx_storage,
        .end = rx_storage + ATL_RX_MAX_LEN,
    };
    assert(!atl_rx_length_ok(NULL, 0));
    assert(atl_rx_length_ok(&rx_iob, ATL_RX_MAX_LEN));
    assert(!atl_rx_length_ok(&rx_iob, ATL_RX_MAX_LEN + 1));
    rx_iob.end = rx_storage + ATL_RX_MAX_LEN - 1;
    assert(!atl_rx_length_ok(&rx_iob, ATL_RX_MAX_LEN));

    assert(marvell_memtest_match(0x1d6a, 0x0001) != NULL);
    assert(marvell_memtest_match(0x1d6a, 0x00c0) != NULL);
    assert(marvell_memtest_match(0x1d6a, 0x34c0) != NULL);
    assert(marvell_memtest_match(0x1d6a, 0x11c0) != NULL);
    assert(marvell_memtest_match(0x1d6a, 0x12c0) != NULL);
    assert(marvell_memtest_match(0x1d6a, 0xffff) == NULL);
    assert(marvell_memtest_match(0x8086, 0x0001) == NULL);
    assert(atl_hw_id(0x1d6a, 0x0001)->driver_data == ATL_FLAG_A1);
    assert(atl_hw_id(0x1d6a, 0x00c0)->driver_data == ATL_FLAG_A2);
    assert(atl_hw_id(0x1d6a, 0x34c0)->driver_data == ATL_FLAG_A2);
    assert(atl_hw_id(0x1d6a, 0x11c0)->driver_data == ATL_FLAG_A2);
    assert(ATL_RX_BUFFERS < ATL_RING_SIZE);
    assert(ATL2_FINISH_ACK_TIMEOUT_US == 100000u);

    struct atl_ring ring = {.sw_head = 0, .sw_tail = ATL_RX_BUFFERS};
    assert(atl_ring_used(&ring) == ATL_RX_BUFFERS);
    ring.sw_head = 1;
    assert(atl_ring_used(&ring) == ATL_RX_BUFFERS - 1);
    struct atl_ring full = {.sw_head = 0, .sw_tail = ATL_RING_SIZE - 1};
    assert(atl_ring_full(&full));

    net_interface_t n = init(0x0001);
    n.arena.size = 0;
    assert(!marvell_memtest_start(&n));
    assert(marvell_memtest_stop(netdrv_memtest_state(&n)));

    memset(compat_storage, 0, sizeof compat_storage);
    memset(tx_descs, 0, sizeof tx_descs);
    net_interface_t q = {
        .arena = {.physical = 0x200000, .cpu = (uintptr_t)compat_storage, .size = sizeof compat_storage},
        .driver_offset = 0};
    q.arena.used = sizeof(marvell_memtest_state_t);
    marvell_memtest_state_t *qs = (marvell_memtest_state_t *)compat_storage;
    struct net_device netdev;
    struct atl_nic nic;
    memset(&netdev, 0, sizeof netdev);
    memset(&nic, 0, sizeof nic);
    nic.regs = (void *)0x10000;
    nic.tx_ring.ring = tx_descs;
    nic.tx_ring.length = ATL_RING_SIZE;
    netdev.priv = &nic;
    qs->netdev = &netdev;
    qs->active = true;
    ipxe_compat_set_context(&q);
    uint8_t frame[60] = {42};
    for (unsigned i = 0; i < 40; i++) {
        assert(marvell_memtest_transmit(qs, frame, sizeof frame));
        struct atl_desc_tx_wb *tx = (struct atl_desc_tx_wb *)nic.tx_ring.ring +
                                    nic.tx_ring.sw_head;
        tx->status = cpu_to_le32(ATL_TX_DESC_STATUS_DD);
        atl_poll_tx(&netdev);
        assert(netdev.tx_head == netdev.tx_tail);
        assert(nic.tx_ring.sw_head == nic.tx_ring.sw_tail);
    }

    memset(q.diag, 0, sizeof q.diag);
    nic.flags = ATL_FLAG_A1;
    nic.tx_ring.map.phys = 0x1122334455667788ULL;
    nic.rx_ring.map.phys = 0x99aabbccddeeff00ULL;
    nic.tx_ring.sw_head = 0x11;
    nic.tx_ring.sw_tail = 0x22;
    nic.rx_ring.sw_head = 0x33;
    nic.rx_ring.sw_tail = 0x44;
    nic.link_state = 0x55aa55aa;
    nic.mbox_addr = 0xaa55aa55;
    net_write32(0x10000 + ATL_LINK_ST, 0x12345678);
    net_write32(0x10000 + ATL_FW_VER, 0x00010203);
    net_write32(0x10000 + 0x1c, 0x00000405);
    net_write32(0x10000 + 0x6800, 0x00000011);
    net_write32(0x10000 + 0x8800, 0x00000022);
    net_write32(0x10000 + 0x6818, 0x00000033);
    net_write32(0x10000 + 0x120, 0x00000044);
    marvell_memtest_diag(&q, qs);
    assert(q.diag[0] == ATL_FLAG_A1);
    assert(q.diag[1] == 0x12345678);
    assert(q.diag[2] == 0x00010203);
    assert(q.diag[3] == 0x00000405);
    assert(q.diag[4] == 0x55667788);
    assert(q.diag[5] == 0x11223344);
    assert(q.diag[6] == 0xddeeff00);
    assert(q.diag[7] == 0x99aabbcc);
    assert(q.diag[8] == 0x00220011);
    assert(q.diag[9] == 0x00440033);
    assert(q.diag[10] == 0x00000011);
    assert(q.diag[11] == 0x00000022);
    assert(q.diag[12] == 0x00000033);
    assert(q.diag[13] == 0x00000044);
    assert(q.diag[14] == 0x55aa55aa);
    assert(q.diag[15] == 0xaa55aa55);

    memset(q.diag, 0, sizeof q.diag);
    nic.flags = ATL_FLAG_A2;
    net_write32(0x10000 + ATL2_MIF_SHARED_BUF_OUT + ATL2_LINK_STS_OUT_OFF,
                0x00000066);
    net_write32(0x10000 + ATL2_MIF_SHARED_BUF_OUT + ATL2_FW_OUT_OFF,
                0x00000077);
    net_write32(0x10000 + ATL2_GLB_RST_CTRL2, 0x00000088);
    marvell_memtest_diag(&q, qs);
    assert(q.diag[0] == ATL_FLAG_A2);
    assert(q.diag[1] == 0x00000066);
    assert(q.diag[2] == 0x00000077);
    assert(q.diag[3] == 0x00000088);
    assert(q.diag[13] == 0);

    puts("Marvell: re-imported match, A1/A2 selection, budget, ring, TX queue completion and diagnostics passed");
}
