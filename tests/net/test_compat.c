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
#include "../../lib/string.h"
#include "../../system/heap.h"
#include "../../system/net/ipxe/ipxe_compat.h"
#include <ipxe/dma.h>
#include <ipxe/errno.h>
#include <ipxe/if_ether.h>
#include <ipxe/iobuf.h>
#include <ipxe/malloc.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include "../../system/net/drivers/memtest_common.h"

static uint8_t pool_a[128 * 1024] __attribute__((aligned(4096)));
static uint8_t pool_b[128 * 1024] __attribute__((aligned(4096)));

uintptr_t heap_mark(heap_type_t id)
{
    (void)id;
    return 0;
}

void heap_rewind(heap_type_t id, uintptr_t value)
{
    (void)id;
    (void)value;
}

uintptr_t heap_alloc(heap_type_t id, size_t size, uintptr_t alignment)
{
    (void)id;
    (void)size;
    (void)alignment;
    return 0x100000;
}

uintptr_t map_region(uintptr_t physical, size_t size, bool startup)
{
    (void)physical;
    (void)size;
    (void)startup;
    return (uintptr_t)pool_a;
}

uint8_t pci_config_read8(int bus, int dev, int func, int reg)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    return 0;
}

uint16_t pci_config_read16(int bus, int dev, int func, int reg)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    return 0;
}

uint32_t pci_config_read32(int bus, int dev, int func, int reg)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    return 0;
}

void pci_config_write8(int bus, int dev, int func, int reg, uint8_t value)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    (void)value;
}

void pci_config_write16(int bus, int dev, int func, int reg, uint16_t value)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    (void)value;
}

void pci_config_write32(int bus, int dev, int func, int reg, uint32_t value)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    (void)value;
}

static uint32_t mmio_offset;
uintptr_t net_mmio_map(const net_bar_t *bar, uint32_t offset, uint32_t size)
{
    (void)bar;
    (void)size;
    mmio_offset = offset;
    return 0x10000;
}

static unsigned rx_calls;

void net_ethernet_receive(net_interface_t *interface, const uint8_t *frame, size_t length)
{
    (void)interface;
    (void)frame;
    (void)length;
    rx_calls++;
}

static size_t xmit_len;

static int test_xmit_ok(struct net_device *netdev, struct io_buffer *iobuf)
{
    (void)netdev;
    xmit_len = iob_len(iobuf);
    return 0;
}

static int test_xmit_fail(struct net_device *netdev, struct io_buffer *iobuf)
{
    (void)netdev;
    (void)iobuf;
    return -EIO;
}

static int test_xmit_busy(struct net_device *netdev, struct io_buffer *iobuf)
{
    (void)netdev;
    (void)iobuf;
    return -ENOBUFS;
}

int main(void)
{
    net_interface_t a = {
        .arena = {.physical = 0x100000, .cpu = (uintptr_t)pool_a, .size = sizeof pool_a}};
    net_interface_t b = {
        .arena = {.physical = 0x200000, .cpu = (uintptr_t)pool_b, .size = sizeof pool_b}};
    struct ipxe_compat_context contexts[IPXE_COMPAT_MAX_CONTEXTS];
    struct io_buffer *tmp_iob = NULL;

    assert(IPXE_COMPAT_IOBUF_COUNT == (CONFIG_NET_RX ? 40 : 32));

    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    struct io_buffer *iob = alloc_iob(128);
    assert(iob != NULL);
    physaddr_t base = iob_dma(iob);
    assert(base);
    iob_reserve(iob, 64);
    assert(iob_dma(iob) == base + 64);
    assert(iob_map_tx(iob, NULL) == 0);
    assert(iob_dma(iob) == base + 64);
    assert(dma(&iob->map, (uint8_t *)iob->data + 16) == base + 80);
    free_iob(iob);

    struct dma_mapping map;
    memset(&map, 0, sizeof map);
    void *dma_buffer = dma_alloc(NULL, &map, 128, 16);
    assert(dma_buffer && map.phys);
    assert(dma(&map, dma_buffer) == map.phys);
    assert(dma(&map, (uint8_t *)dma_buffer + 32) == map.phys + 32);
    dma_free(&map, dma_buffer, 128);

    struct net_device netdev;
    memset(&netdev, 0, sizeof netdev);
    struct io_buffer *first = alloc_iob(60);
    struct io_buffer *middle = alloc_iob(60);
    struct io_buffer *last = alloc_iob(60);
    assert(first && middle && last);
    assert(netdev_tx_enqueue(&netdev, first) == 0);
    assert(netdev_tx_enqueue(&netdev, middle) == 0);
    assert(netdev_tx_enqueue(&netdev, last) == 0);
    netdev_tx_complete(&netdev, last);
    assert(netdev.tx_head - netdev.tx_tail == 2);
    netdev_tx_complete_next(&netdev);
    assert(netdev.tx_head - netdev.tx_tail == 1);
    netdev_tx_err(&netdev, middle, -EIO);
    assert(netdev.tx_head == netdev.tx_tail);
    netdev_tx_complete_next(&netdev);
    netdev_tx_err(&netdev, NULL, -EIO);
    assert(netdev_tx_enqueue(&netdev, NULL) == -EINVAL);

    for (unsigned i = 0; i < NETDEV_TX_QUEUE_LEN; i++) {
        struct io_buffer *queued = alloc_iob(60);
        assert(queued && netdev_tx_enqueue(&netdev, queued) == 0);
    }
    struct io_buffer dummy;
    memset(&dummy, 0, sizeof dummy);
    assert(netdev_tx_enqueue(&netdev, &dummy) == -ENOBUFS);
    netdev_tx_reset(&netdev);
    assert(netdev.tx_head == 0 && netdev.tx_tail == 0);

    /* The transmit helper always queues frames so drivers that complete
     * through netdev_tx_complete() can remove them cleanly. */
    static const uint8_t tx_frame[ETH_ZLEN] = {0};
    xmit_len = 0;
    assert(net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                      NET_MEMTEST_TX_NONE, test_xmit_ok));
    assert(xmit_len == ETH_ZLEN && netdev.tx_head - netdev.tx_tail == 1);
    struct io_buffer *tx_iob = netdev.tx_queue[netdev.tx_tail % NETDEV_TX_QUEUE_LEN];
    assert(tx_iob != NULL);
    netdev_tx_complete(&netdev, tx_iob);
    assert(netdev.tx_head == netdev.tx_tail && !ipxe_compat_faulted());
    xmit_len = 0;
    assert(net_memtest_transmit_frame(&netdev, tx_frame, 1,
                                      NET_MEMTEST_TX_PAD, test_xmit_ok));
    assert(xmit_len == ETH_ZLEN && netdev.tx_head - netdev.tx_tail == 1);
    tx_iob = netdev.tx_queue[netdev.tx_tail % NETDEV_TX_QUEUE_LEN];
    assert(tx_iob != NULL);
    netdev_tx_complete(&netdev, tx_iob);
    assert(netdev.tx_head == netdev.tx_tail && !ipxe_compat_faulted());
    assert(!net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                       NET_MEMTEST_TX_NONE, test_xmit_fail));
    assert(netdev.tx_head == netdev.tx_tail && !ipxe_compat_faulted());
    net_interface_t tx_iface = {0};
    netdev.iface = &tx_iface;
    assert(!net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                       NET_MEMTEST_TX_NONE, test_xmit_busy));
    assert(tx_iface.tx_busy && netdev.tx_head == netdev.tx_tail);
    assert(net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                      NET_MEMTEST_TX_NONE, test_xmit_ok));
    assert(!tx_iface.tx_busy && netdev.tx_head - netdev.tx_tail == 1);
    netdev_tx_reset(&netdev);
    netdev.iface = NULL;

    /* A full compatibility TX queue is classified as transient busy. */
    struct io_buffer *queued[NETDEV_TX_QUEUE_LEN];
    for (unsigned i = 0; i < NETDEV_TX_QUEUE_LEN; i++) {
        queued[i] = alloc_iob(60);
        assert(queued[i] && netdev_tx_enqueue(&netdev, queued[i]) == 0);
    }
    tx_iface.tx_busy = false;
    netdev.iface = &tx_iface;
    xmit_len = 0;
    assert(!net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                       NET_MEMTEST_TX_NONE, test_xmit_ok));
    assert(tx_iface.tx_busy && xmit_len == 0);
    assert(netdev.tx_head - netdev.tx_tail == NETDEV_TX_QUEUE_LEN);
    netdev_tx_reset(&netdev);
    netdev.iface = NULL;

    /* A corrupt compatibility TX queue is a genuine error, not busy. */
    struct net_device corrupt_dev;
    memset(&corrupt_dev, 0, sizeof corrupt_dev);
    corrupt_dev.tx_head = NETDEV_TX_QUEUE_LEN + 1;
    tx_iface.tx_busy = true;
    corrupt_dev.iface = &tx_iface;
    xmit_len = 0;
    assert(!net_memtest_transmit_frame(&corrupt_dev, tx_frame, sizeof tx_frame,
                                       NET_MEMTEST_TX_NONE, test_xmit_ok));
    assert(!tx_iface.tx_busy && xmit_len == 0 && corrupt_dev.tx_head == NETDEV_TX_QUEUE_LEN + 1);
    corrupt_dev.iface = NULL;

    /* A dynamic target receives, while a static neighbour bypasses RX. */
    net_interface_t rx_iface;
    memset(&rx_iface, 0, sizeof rx_iface);
    netdev.iface = &rx_iface;
    struct io_buffer *rx_iob = alloc_iob(60);
    assert(rx_iob != NULL);
    netdev_rx(&netdev, rx_iob);
    assert(rx_calls == 1);
    rx_iface.target.neighbor_static = false;
    rx_iob = alloc_iob(60);
    assert(rx_iob != NULL);
    unsigned rx_drops_before = rx_iface.rx_drops;
    netdev_rx_err(&netdev, rx_iob, -EIO);
    assert(rx_iface.rx_drops == rx_drops_before + 1);
    rx_iface.target.neighbor_static = true;
    rx_iob = alloc_iob(60);
    assert(rx_iob != NULL);
    netdev_rx(&netdev, rx_iob);
    assert(rx_calls == 1);

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_set_context(&a);
    iob = alloc_iob(64);
    assert(iob != NULL);
    free_iob(iob);
    ipxe_compat_set_context(&b);
    iob = alloc_iob(64);
    assert(iob != NULL);
    free_iob(iob);

    assert(net_arena_reset(&a.arena, 0));
    assert(net_arena_reset(&b.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    struct io_buffer *a_iobs[IPXE_COMPAT_IOBUF_COUNT];
    for (unsigned i = 0; i < IPXE_COMPAT_IOBUF_COUNT; i++) {
        a_iobs[i] = alloc_iob(64);
        assert(a_iobs[i] != NULL);
    }
    struct io_buffer *full_iob = NULL;
    assert(alloc_iob_checked(64, &full_iob) == -ENOBUFS && !full_iob);
    assert(alloc_iob(64) == NULL);
    tx_iface.tx_busy = false;
    netdev.iface = &tx_iface;
    xmit_len = 0;
    assert(!net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                       NET_MEMTEST_TX_NONE, test_xmit_ok));
    assert(tx_iface.tx_busy && xmit_len == 0 && netdev.tx_head == netdev.tx_tail);
    netdev.iface = NULL;
    ipxe_compat_set_context(&b);
    struct io_buffer *b_iobs[IPXE_COMPAT_IOBUF_COUNT];
    for (unsigned i = 0; i < IPXE_COMPAT_IOBUF_COUNT; i++) {
        b_iobs[i] = alloc_iob(64);
        assert(b_iobs[i] != NULL);
    }
    assert(alloc_iob(64) == NULL);
    for (unsigned i = 0; i < IPXE_COMPAT_IOBUF_COUNT; i++) {
        free_iob(a_iobs[i]);
    }

    /* An unusable pool is reported so driver start can reject the link. */
    assert(net_arena_reset(&a.arena, 0));
    uint32_t used_before = a.arena.used;
    size_t arena_size = a.arena.size;
    a.arena.size = 4096;
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    contexts[0].iob_off = 0xdead;
    contexts[0].data_off = 0xbeef;
    tmp_iob = NULL;
    assert(alloc_iob_checked(64, &tmp_iob) == -ENOMEM && !tmp_iob);
    assert(alloc_iob(64) == NULL);
    assert(ipxe_compat_pool_failed());
    tx_iface.tx_busy = true;
    netdev.iface = &tx_iface;
    xmit_len = 0;
    assert(!net_memtest_transmit_frame(&netdev, tx_frame, sizeof tx_frame,
                                       NET_MEMTEST_TX_NONE, test_xmit_ok));
    assert(!tx_iface.tx_busy && xmit_len == 0 && netdev.tx_head == netdev.tx_tail);
    netdev.iface = NULL;
    assert(contexts[0].iob_off == 0 && contexts[0].data_off == 0);
    assert(a.arena.used == used_before);
    a.arena.size = arena_size;
    ipxe_compat_bind_contexts(contexts, 2);

    /* A failed DMA translation rolls the arena reservation back. */
    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    uint64_t saved_physical = a.arena.physical;
    a.arena.physical = UINT64_MAX;
    assert(alloc_iob(64) == NULL && ipxe_compat_pool_failed());
    assert(a.arena.used == 0 && a.arena.physical == UINT64_MAX);
    a.arena.physical = saved_physical;
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    iob = alloc_iob(64);
    assert(iob != NULL);
    free_iob(iob);

    /* An invalid context count falls back to the single fallback context. */
    ipxe_compat_bind_contexts(contexts, IPXE_COMPAT_MAX_CONTEXTS + 1);
    struct ipxe_compat_fault_detail bind_detail;
    ipxe_compat_fault_detail(&bind_detail);
    assert(bind_detail.count == 1 && !ipxe_compat_faulted());

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_set_context(&a);
    iob = alloc_iob(64);
    assert(iob != NULL);
    physaddr_t inactive_phys = iob_dma(iob);
    assert(inactive_phys);
    ipxe_compat_enter(&b);
    assert(virt_to_bus(iob->data) == inactive_phys);
    struct dma_mapping inactive_map;
    memset(&inactive_map, 0, sizeof inactive_map);
    assert(dma_map(NULL, &inactive_map, iob->data, 1, DMA_TX) == 0);
    assert(dma(&inactive_map, iob->data) == inactive_phys);
    ipxe_compat_enter(&a);
    free_iob(iob);
    for (unsigned i = 0; i < IPXE_COMPAT_IOBUF_COUNT; i++) {
        free_iob(b_iobs[i]);
    }
    ipxe_compat_reset();
    assert(alloc_iob(64) == NULL);

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    iob = alloc_iob(64);
    assert(iob != NULL);
    contexts[0].magic = 0;
    assert(alloc_iob(64) == NULL);
    free_iob(iob);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_CONTEXT_MAGIC);
    struct ipxe_compat_fault_detail detail;
    ipxe_compat_fault_detail(&detail);
    assert(detail.reason == IPXE_COMPAT_FAULT_CONTEXT_MAGIC);
    assert(detail.operation == IPXE_COMPAT_OP_FREE);
    assert(detail.slot == 0);
    assert(detail.magic == 0);
    assert(detail.expected_magic == IPXE_COMPAT_CONTEXT_MAGIC);
    assert(detail.iface == (uintptr_t)&a);
    ipxe_compat_reset();
    assert(!ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_NONE);

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    contexts[0].tail_magic = 0;
    ipxe_compat_validate();
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_CONTEXT_TAIL_MAGIC);
    ipxe_compat_fault_detail(&detail);
    assert(detail.operation == IPXE_COMPAT_OP_VALIDATE);
    assert(detail.slot == 0);
    assert(detail.magic == IPXE_COMPAT_CONTEXT_MAGIC);
    assert(detail.tail_magic == 0);
    assert(detail.expected_tail_magic == IPXE_COMPAT_CONTEXT_TAIL_MAGIC);
    ipxe_compat_reset();

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    ipxe_compat_set_context(&b);
    net_interface_t extra;
    memset(&extra, 0, sizeof extra);
    ipxe_compat_set_context(&extra);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_CONTEXT_SLOT);
    ipxe_compat_fault_detail(&detail);
    assert(detail.operation == IPXE_COMPAT_OP_SET_CONTEXT);
    assert(detail.slot == -1 && detail.address == (uintptr_t)&extra);
    ipxe_compat_reset();

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    contexts[0].phys_count = IPXE_COMPAT_PHYS_MAX + 1;
    ipxe_compat_validate();
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_CONTEXT_PHYS);
    ipxe_compat_reset();

    assert(net_arena_reset(&a.arena, 0));
    assert(net_arena_reset(&b.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    ipxe_compat_set_context(&b);
    contexts[0].magic = 0;
    ipxe_compat_enter(&a);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_CONTEXT_MAGIC);
    ipxe_compat_fault_detail(&detail);
    assert(detail.operation == IPXE_COMPAT_OP_ENTER);
    assert(detail.slot == 0);
    assert(detail.iface == (uintptr_t)&a);
    ipxe_compat_reset();

    assert(net_arena_reset(&a.arena, 0));
    assert(net_arena_reset(&b.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    ipxe_compat_set_context(&b);
    iob = alloc_iob(64);
    assert(iob != NULL);
    memset(&contexts[0], 0, sizeof contexts[0]);
    free_iob(iob);
    assert(!ipxe_compat_faulted());

    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);
    iob = alloc_iob(64);
    assert(iob != NULL);
    free_iob(iob);
    assert(!ipxe_compat_faulted());
    free_iob(iob);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_FREE_DOUBLE);
    ipxe_compat_reset();

    struct io_buffer stray_iob;
    memset(&stray_iob, 0, sizeof stray_iob);
    free_iob(&stray_iob);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_FREE_UNKNOWN);
    ipxe_compat_reset();

    struct net_device ops_dev;
    memset(&ops_dev, 0, sizeof ops_dev);
    netdev_init(&ops_dev);
    assert(ops_dev.refcnt.count == 1);
    netdev_nullify(&ops_dev);

    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_set_context(&a);
    iob = alloc_iob(1);
    assert(iob != NULL && (size_t)((uint8_t *)iob->end - (uint8_t *)iob->data) >= ETH_ZLEN);
    iob_put(iob, ETH_ZLEN);
    iob_unput(iob, 4);
    iob_pad(iob, ETH_ZLEN);
    assert(iob_len(iob) == ETH_ZLEN);
    free_iob(iob);
    assert(alloc_iob(IPXE_COMPAT_IOBUF_SIZE + 1) == NULL);
    assert(alloc_etherdev(SIZE_MAX) == NULL);
    free_iob(NULL);
    struct io_buffer *unqueued = alloc_iob(60);
    assert(unqueued != NULL);
    netdev_tx_complete(&netdev, unqueued);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_TX_UNQUEUED);
    ipxe_compat_fault_detail(&detail);
    assert(detail.operation == IPXE_COMPAT_OP_TX &&
           detail.address == (uintptr_t)unqueued);
    ipxe_compat_reset();
    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_bind_contexts(contexts, 2);
    ipxe_compat_set_context(&a);

    struct dma_mapping strict_map;
    uint8_t unknown;
    memset(&strict_map, 0, sizeof strict_map);
    assert(dma_map(NULL, &strict_map, &unknown, 1, DMA_TX) == -ENOTSUP);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_DMA_UNMAPPED);
    ipxe_compat_fault_detail(&detail);
    assert(detail.operation == IPXE_COMPAT_OP_MAP &&
           detail.address == (uintptr_t)&unknown);
    ipxe_compat_reset();
    ipxe_compat_set_context(&a);
    iob = alloc_iob(64);
    assert(iob != NULL);
    assert(dma_map(NULL, &strict_map, iob->data, iob_len(iob), DMA_TX) == 0);
    assert(dma(&strict_map, iob->data) == iob_dma(iob));
    free_iob(iob);
    assert(!ipxe_compat_faulted());
    /* Unmapped addresses fault rather than returning a bogus physaddr. */
    assert(virt_to_bus(&unknown) == 0);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_DMA_UNMAPPED);

    assert(net_arena_reset(&a.arena, 0));
    assert(net_arena_reset(&b.arena, 0));
    ipxe_compat_reset();
    ipxe_compat_set_context(&a);
    void *first_phys = malloc_phys(1, 16);
    assert(first_phys != NULL);
    physaddr_t first_bus = virt_to_bus(first_phys);
    assert(dma_map(NULL, &strict_map, first_phys, 1, DMA_TX) == 0);
    assert(dma_map(NULL, &strict_map, first_phys, 2, DMA_TX) == -ENOTSUP);
    assert(ipxe_compat_faulted());
    assert(ipxe_compat_fault_reason() == IPXE_COMPAT_FAULT_DMA_RANGE);
    assert(dma_map(NULL, &strict_map, first_phys, SIZE_MAX, DMA_TX) == -ENOTSUP);
    ipxe_compat_set_context(&b);
    assert(virt_to_bus(first_phys) == first_bus);
    assert(malloc_phys(1, 16) != NULL);
    ipxe_compat_reset();
    ipxe_compat_set_context(&a);
    for (unsigned i = 0; i < IPXE_COMPAT_PHYS_MAX; i++) {
        assert(malloc_phys(1, 16) != NULL);
    }
    assert(malloc_phys(1, 16) == NULL);

    net_interface_t bar_iface;
    memset(&bar_iface, 0, sizeof bar_iface);
    bar_iface.resources.bars[0] = (net_bar_t){.base = 0x1000, .size = 0x100, .index = 0};
    bar_iface.resources.bars[1] = (net_bar_t){.base = 0x3000, .size = 0x200, .index = 2};
    bar_iface.resources.bars[2] = (net_bar_t){.base = 0x5000, .size = 0x300, .index = 4};
    bar_iface.resources.bar_count = 3;
    struct pci_device pci;
    memset(&pci, 0, sizeof pci);
    pci.iface = &bar_iface;
    assert(pci_bar_start(&pci, PCI_BASE_ADDRESS_0) == 0x1000);
    assert(pci_bar_size(&pci, PCI_BASE_ADDRESS_2) == 0x200);
    assert(pci_bar_start(&pci, PCI_BASE_ADDRESS_4) == 0x5000);
    assert(pci_bar_start(&pci, 0x14) == 0);
    bar_iface.resources.bar_count = 2;
    assert(pci_bar_start(&pci, PCI_BASE_ADDRESS_4) == 0);
    pci.membase = 0x9000;
    assert(pci_bar_start(&pci, PCI_BASE_ADDRESS_0) == 0x9000);
    bar_iface.resources.bar_count = 3;
    assert(pci_ioremap(&pci, 0x1040, 0x10) == (void *)0x10000);
    assert(mmio_offset == 0x40);
    assert(pci_ioremap(&pci, 0x1200, 0x10) == NULL);

    /* Corrupt TX queue counters are bounded and cannot loop or overrun. */
    struct net_device bad_queue;
    memset(&bad_queue, 0, sizeof bad_queue);
    bad_queue.tx_head = NETDEV_TX_QUEUE_LEN + 1;
    struct io_buffer *bad_iob = alloc_iob(60);
    assert(bad_iob != NULL);
    assert(netdev_tx_enqueue(&bad_queue, bad_iob) == -EIO);
    netdev_tx_complete_next(&bad_queue);
    netdev_tx_reset(&bad_queue);
    assert(bad_queue.tx_head == 0 && bad_queue.tx_tail == 0);
    free_iob(bad_iob);

    /* A CPU mapping failure rolls the arena reservation back. */
    assert(net_arena_reset(&a.arena, 0));
    ipxe_compat_reset();
    ipxe_compat_set_context(&a);
    uintptr_t saved_cpu = a.arena.cpu;
    uint32_t saved_used = 16;
    a.arena.used = saved_used;
    a.arena.cpu = UINTPTR_MAX - 8;
    assert(malloc(16) == NULL);
    assert(a.arena.used == saved_used);
    a.arena.cpu = saved_cpu;
    a.arena.used = 0;

    puts("compat: DMA, queue, context, netdevice, BAR, iobuf, pool-failure and unmapped-DMA hardening passed");
    return 0;
}
