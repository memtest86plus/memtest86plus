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
#include "../../system/net/drivers/bnxt/bnxt_memtest.c"

static uint8_t regs[0x20000];
static uint8_t storage[192 * 1024] __attribute__((aligned(4096)));
static uint16_t pci_command;

#if CONFIG_NET_RX
#define TEST_BNXT_DEVICE 0x1750
#else
#define TEST_BNXT_DEVICE 0x16d8
#endif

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

uint64_t net_read64(uintptr_t a)
{
    return net_read32(a) | (uint64_t)net_read32(a + 4) << 32;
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

void net_write64(uintptr_t a, uint64_t v)
{
    net_write32(a, v);
    net_write32(a + 4, v >> 32);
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
                           .vendor = 0x14e4, .device = TEST_BNXT_DEVICE, .driver = NET_DRIVER_BNXT},
            .command = 0,
            .bars = {{.base = 0xfebc0000, .size = 0x20000, .index = 0}},
            .bar_count = 1}};
    return n;
}

static void test_hardening(void)
{
    struct io_buffer iob;
    uint8_t frame[64];
    struct bnxt bp = {0};
    struct rx_pkt_cmpl rx_cmp = {0};
    struct rx_pkt_cmpl_hi rx_cmp_hi = {0};

    memset(frame, 0, sizeof frame);
    iob_populate(&iob, frame, MAC_HDR_SIZE - 1, sizeof frame);
    assert(bnxt_add_vlan(&iob, 0x1234) == 1);
    assert(iob_len(&iob) == MAC_HDR_SIZE - 1);

    iob_populate(&iob, frame, MAC_HDR_SIZE, MAC_HDR_SIZE + VLAN_HDR_SIZE - 1);
    assert(bnxt_add_vlan(&iob, 0x1234) == 1);

    iob_populate(&iob, frame, 60, sizeof frame);
    assert(bnxt_add_vlan(&iob, 0x1234) == 0);
    assert(iob_len(&iob) == 64);
    assert(frame[12] == 0x81);
    assert(frame[13] == 0x00);
    assert(frame[14] == 0x12);
    assert(frame[15] == 0x34);
    assert(bnxt_get_pkt_vlan((char *)frame, 64) == 0x1234);
    assert(bnxt_get_pkt_vlan((char *)frame, MAC_HDR_SIZE + 3) == 0);

    iob_populate(&iob, frame, 10, 20);
    assert(bnxt_rx_dump_len(&iob, 100) == 20);
    assert(bnxt_rx_dump_len(&iob, 15) == 15);

    iob_populate(&iob, frame, 0, sizeof frame);
    assert(bnxt_rx_drop(&bp, &iob, &rx_cmp, &rx_cmp_hi,
                        MAC_HDR_SIZE - 1) == 3);
    assert(bp.rx.drop_len == 1);
    assert(bnxt_rx_drop(&bp, &iob, &rx_cmp, &rx_cmp_hi,
                        MAX_ETHERNET_PACKET_BUFFER_SIZE + 1) == 3);
    assert(bp.rx.drop_len == 2);

    iob_populate(&iob, frame, 0, 32);
    assert(bnxt_rx_drop(&bp, &iob, &rx_cmp, &rx_cmp_hi, 40) == 3);
    assert(bp.rx.drop_len == 3);
}

static void test_arena_sizing(void)
{
    /* Mirror net_init(): the driver memory covers the interface, the log
     * queue and the driver's own allocations, rounded up to a page, minus
     * the trailing guard.  Then replay the real allocation order and
     * alignment.  The final iobuf data block is the one that used to fail
     * by 16 bytes, leaving RX and TX with no buffers. */
    size_t required = sizeof(net_interface_t) + bnxt_memtest_memory_size() +
                      sizeof(net_queue_t);
    size_t bytes = (required + 4095) & ~(size_t)4095;
    if (bytes - required < 4 * sizeof(uint32_t)) {
        bytes += 4096;
    }
    bytes += 4096; /* net_init() alignment page */
    net_arena_t arena = {.cpu = 0x100000, .size = bytes - 4 * sizeof(uint32_t)};
    uint32_t off;

    assert(net_arena_take(&arena, sizeof(net_interface_t), 16, &off) != NULL);
    assert(net_arena_take(&arena, sizeof(net_queue_t), 16, &off) != NULL);
    assert(net_arena_take(&arena, sizeof(bnxt_memtest_state_t), 16, &off) != NULL);
    assert(net_arena_take(&arena, sizeof(struct net_device) + sizeof(struct bnxt), 16, &off) != NULL);
    assert(net_arena_take(&arena, REQ_BUFFER_SIZE, REQ_BUFFER_SIZE, &off) != NULL);
    assert(net_arena_take(&arena, RESP_BUFFER_SIZE, RESP_BUFFER_SIZE, &off) != NULL);
    assert(net_arena_take(&arena, DMA_BUFFER_SIZE, DMA_BUFFER_SIZE, &off) != NULL);
    assert(net_arena_take(&arena, TX_RING_BUFFER_SIZE, DMA_ALIGN_4K, &off) != NULL);
#if CONFIG_NET_RX
    assert(net_arena_take(&arena, RX_RING_BUFFER_SIZE, DMA_ALIGN_4K, &off) != NULL);
#endif
    assert(net_arena_take(&arena, CQ_RING_BUFFER_SIZE, BNXT_DMA_ALIGNMENT, &off) != NULL);
#if CONFIG_NET_RX
    assert(net_arena_take(&arena, NQ_RING_BUFFER_SIZE, BNXT_DMA_ALIGNMENT, &off) != NULL);
#endif
    assert(net_arena_take(&arena,
                          IPXE_COMPAT_IOBUF_COUNT * sizeof(struct io_buffer), 16, &off) != NULL);
    assert(net_arena_take(&arena,
                          IPXE_COMPAT_IOBUF_COUNT * IPXE_COMPAT_IOBUF_SIZE, 4096, &off) != NULL);
}

int main(void)
{
    assert(TEST_BUDGET_FITS(bnxt_memtest_memory_size(), BNXT_MEMORY_BUDGET));
    test_arena_sizing();
    assert(MAX_ETHERNET_PACKET_BUFFER_SIZE == NET_RX_FRAME_MAX);
    assert(bnxt_memtest_match(0x14e4, 0x16d8) != NULL);
#if CONFIG_NET_RX
    assert(bnxt_memtest_match(0x14e4, 0x1750) != NULL);
    assert(bnxt_memtest_match(0x14e4, 0x1761) != NULL);
    assert(bnxt_memtest_match(0x14e4, 0x1762) != NULL);
#else
    assert(bnxt_memtest_match(0x14e4, 0x1750) == NULL);
    assert(bnxt_memtest_match(0x14e4, 0x1761) == NULL);
    assert(bnxt_memtest_match(0x14e4, 0x1762) == NULL);
    assert(bnxt_memtest_match(0x14e4, 0x16e3) == NULL);
#endif
    assert(bnxt_memtest_match(0x14e4, 0x1806) == NULL);
    assert(bnxt_memtest_match(0x14e4, 0xffff) == NULL);
    assert(bnxt_memtest_match(0x8086, 0x1750) == NULL);
    assert(bnxt_memtest_match(0x8086, 0x16d8) == NULL);
    test_hardening();

    net_interface_t n = init();
    n.arena.size = 0;
    assert(!bnxt_memtest_start(&n));
    assert(bnxt_memtest_stop(netdrv_memtest_state(&n)));

    struct bnxt bp = {
        .chip_num = 0x1750,
        .chip_id = 0x1806,
        .pf_num = 1,
        .port_idx = 2,
        .queue_id = 3,
        .flags = 0x12345678,
        .hwrm_cmd_timeout = 2000,
        .hwrm_spec_code = 0x1234,
        .last_resp_code = 0x5678,
        .seq_id = 0x9abc,
        .link_status = 1,
        .current_link_speed = 0x2710,
        .link_set = 0xdeadbeef,
        .tx = {.prod_id = 0x11, .cons_id = 0x22, .ring_cnt = 0x33},
        .rx = {.cons_id = 0x44, .ring_cnt = 0x55, .iob_cnt = 0x66},
        .cq = {.cons_id = 0x77, .ring_cnt = 0x88},
        .nq = {.cons_id = 0x99, .ring_cnt = 0xaa},
        .tx_mapping = {.phys = 0x1122334455667788ULL},
        .rx_mapping = {.phys = 0x99aabbccddeeff00ULL},
    };
    memset(n.diag, 0, sizeof n.diag);
    bnxt_diag(&n, &bp);
    assert(n.diag[0] == 0x00001750);
    assert(n.diag[1] == 0x00001806);
    assert(n.diag[2] == 0x00030201);
    assert(n.diag[3] == 0x12345678);
    assert(n.diag[4] == 0x123407d0);
    assert(n.diag[5] == 0x9abc5678);
    assert(n.diag[6] == 0x27100001);
    assert(n.diag[7] == 0xdeadbeef);
    assert(n.diag[8] == 0x00220011);
    assert(n.diag[9] == 0x00550044);
    assert(n.diag[10] == 0x00880077);
    assert(n.diag[11] == 0x00aa0099);
    assert(n.diag[12] == 0x00660033);
    assert(n.diag[13] == 0x55667788);
    assert(n.diag[14] == 0x11223344);
    assert(n.diag[15] == 0xddeeff00);
    assert(n.diag[16] == 0x99aabbcc);

    /* Wrapper recovery cleanup resets stale compatibility TX state and reports
     * a recovery that did not finish. */
    memset(n.diag, 0, sizeof n.diag);
    struct net_device recover_dev = {.priv = &bp};
    netdrv_memtest_state_t recover_state = {.netdev = &recover_dev};
    memset(&bp.tx.iob, 0, sizeof bp.tx.iob);
    bp.tx.iob[0] = (struct io_buffer *)&recover_state;
    bp.tx.prod_id = 0;
    bp.tx.cons_id = 0;
    bp.er.fw_health_status = 0;
    bnxt_memtest_recovery_cleanup(&recover_state, true, 4, 2);
    assert(recover_state.failed && bp.tx.iob[0] == NULL);

    struct net_device xmit_dev;
    memset(&xmit_dev, 0, sizeof xmit_dev);
    memset(&bp, 0, sizeof bp);
    xmit_dev.priv = &bp;
    struct io_buffer xmit_iob;
    memset(&xmit_iob, 0, sizeof xmit_iob);
    bp.er.er_rst_on = 1;
    assert(bnxt_memtest_xmit(&xmit_dev, &xmit_iob) == -EIO);
    bp.er.er_rst_on = 0;
    bp.tx.ring_cnt = 1;
    assert(bnxt_memtest_xmit(&xmit_dev, &xmit_iob) == -ENOBUFS);

    puts("bnxt: re-imported match, budget, allocation-failure handling, recovery wrapper and diagnostics passed");
}
