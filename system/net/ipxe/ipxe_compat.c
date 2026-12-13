// SPDX-License-Identifier: GPL-2.0-only
#include "ipxe_compat.h"
#include "../core.h"
#include "../dma.h"
#include "../ethernet.h"
#include "../mmio.h"
#include <ipxe/compiler.h>
#include <ipxe/errno.h>
#include <ipxe/if_ether.h>
#include <ipxe/iobuf.h>
#include <ipxe/malloc.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include "../../pci.h"
#include <string.h>
#include "../../../lib/string.h"
#include "../../../lib/unistd.h"

#define COMPAT_PCI_BUS(pci)  (((pci)->busdevfn >> 8) & 0xff)
#define COMPAT_PCI_DEV(pci)  (((pci)->busdevfn >> 3) & 0x1f)
#define COMPAT_PCI_FUNC(pci) ((pci)->busdevfn & 7)

#ifdef NET_HOSTED
static struct ipxe_compat_context compat_fallback;
#endif
/* Must remain BSS: relocation adds the load delta to every statically
 * initialised pointer slot, which would corrupt a runtime heap pointer. */
static struct ipxe_compat_context *compat_contexts;
static unsigned int compat_context_count = 1;
static int compat_current = -1;
/* Fault state: clear, first-fault claimed, or published with complete detail. */
enum {
    COMPAT_FAULT_CLEAR,
    COMPAT_FAULT_CLAIMED,
    COMPAT_FAULT_PUBLISHED,
};
static uint8_t compat_fault_state;
static enum ipxe_compat_fault compat_fault_reason;
#if defined(NET_HOSTED) || CONFIG_NET_DIAGS
static struct ipxe_compat_fault_detail compat_fault_info;
#endif

static struct ipxe_compat_context *compat_context_array(void)
{
#ifdef NET_HOSTED
    return compat_contexts ? compat_contexts : &compat_fallback;
#else
    return compat_contexts;
#endif
}

static struct ipxe_compat_context *compat_context(void)
{
    if (compat_current < 0 || (unsigned int)compat_current >= compat_context_count) {
        return NULL;
    }
    struct ipxe_compat_context *ctx = &compat_context_array()[compat_current];
    return ctx->magic == IPXE_COMPAT_CONTEXT_MAGIC ? ctx : NULL;
}

bool ipxe_compat_faulted(void)
{
    return __atomic_load_n(&compat_fault_state, __ATOMIC_ACQUIRE) == COMPAT_FAULT_PUBLISHED;
}

bool ipxe_compat_pool_failed(void)
{
    struct ipxe_compat_context *ctx = compat_context();
    return ctx && ctx->pool_failed;
}

enum ipxe_compat_fault ipxe_compat_fault_reason(void)
{
    return __atomic_load_n(&compat_fault_state, __ATOMIC_ACQUIRE) == COMPAT_FAULT_PUBLISHED ? compat_fault_reason : IPXE_COMPAT_FAULT_NONE;
}

void ipxe_compat_fault_detail(struct ipxe_compat_fault_detail *detail)
{
    if (!detail) {
        return;
    }
    bool faulted = __atomic_load_n(&compat_fault_state, __ATOMIC_ACQUIRE) == COMPAT_FAULT_PUBLISHED;
    if (faulted) {
#if defined(NET_HOSTED) || CONFIG_NET_DIAGS
        *detail = compat_fault_info;
#else
        memset(detail, 0, sizeof(*detail));
#endif
    } else {
        memset(detail, 0, sizeof(*detail));
    }
    detail->reason = faulted ? compat_fault_reason : IPXE_COMPAT_FAULT_NONE;
    detail->current = compat_current;
    detail->count = compat_context_count;
    detail->expected_magic = IPXE_COMPAT_CONTEXT_MAGIC;
    detail->expected_tail_magic = IPXE_COMPAT_CONTEXT_TAIL_MAGIC;
}

static void compat_fault(enum ipxe_compat_fault reason,
                         enum ipxe_compat_fault_op operation, int slot,
                         const struct ipxe_compat_context *ctx,
                         uintptr_t address)
{
    uint8_t expected = COMPAT_FAULT_CLEAR;
    if (!__atomic_compare_exchange_n(&compat_fault_state, &expected,
                                     COMPAT_FAULT_CLAIMED, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return;
    }
    compat_fault_reason = reason;
#if defined(NET_HOSTED) || CONFIG_NET_DIAGS
    compat_fault_info = (struct ipxe_compat_fault_detail){
        .reason = reason,
        .operation = operation,
        .slot = slot,
        .current = compat_current,
        .count = compat_context_count,
        .magic = ctx ? ctx->magic : 0,
        .expected_magic = IPXE_COMPAT_CONTEXT_MAGIC,
        .tail_magic = ctx ? ctx->tail_magic : 0,
        .expected_tail_magic = IPXE_COMPAT_CONTEXT_TAIL_MAGIC,
        .iface = ctx ? (uintptr_t)ctx->iface : 0,
        .address = address,
    };
#else
    (void)operation;
    (void)slot;
    (void)ctx;
    (void)address;
#endif
    __atomic_store_n(&compat_fault_state, COMPAT_FAULT_PUBLISHED, __ATOMIC_RELEASE);
}

static void compat_clear_fault(void)
{
    compat_fault_reason = IPXE_COMPAT_FAULT_NONE;
#if defined(NET_HOSTED) || CONFIG_NET_DIAGS
    memset(&compat_fault_info, 0, sizeof(compat_fault_info));
#endif
    __atomic_store_n(&compat_fault_state, COMPAT_FAULT_CLEAR, __ATOMIC_RELEASE);
}

static bool compat_context_unused(const struct ipxe_compat_context *ctx)
{
    return ctx->magic == 0 && !ctx->iface && !ctx->used && !ctx->ready &&
           ctx->phys_count == 0 && ctx->tail_magic == 0;
}

static bool compat_check_contexts(enum ipxe_compat_fault_op operation)
{
    for (unsigned int i = 0; i < compat_context_count; i++) {
        const struct ipxe_compat_context *ctx = &compat_context_array()[i];
        if (compat_context_unused(ctx)) {
            continue;
        }
        if (ctx->magic != IPXE_COMPAT_CONTEXT_MAGIC) {
            compat_fault(IPXE_COMPAT_FAULT_CONTEXT_MAGIC, operation, (int)i, ctx, 0);
            return false;
        }
        if (ctx->phys_count > IPXE_COMPAT_PHYS_MAX) {
            compat_fault(IPXE_COMPAT_FAULT_CONTEXT_PHYS, operation, (int)i, ctx, 0);
            return false;
        }
        if (ctx->tail_magic != IPXE_COMPAT_CONTEXT_TAIL_MAGIC) {
            compat_fault(IPXE_COMPAT_FAULT_CONTEXT_TAIL_MAGIC, operation, (int)i, ctx, 0);
            return false;
        }
    }
    return true;
}

void ipxe_compat_validate(void)
{
    (void)compat_check_contexts(IPXE_COMPAT_OP_VALIDATE);
}

static struct net_interface *compat_iface_get(void)
{
    struct ipxe_compat_context *ctx = compat_context();
    return ctx ? ctx->iface : NULL;
}

static int compat_context_find(struct net_interface *iface)
{
    for (unsigned int i = 0; i < compat_context_count; i++) {
        if (compat_context_array()[i].magic == IPXE_COMPAT_CONTEXT_MAGIC && compat_context_array()[i].iface == iface) {
            return (int)i;
        }
    }
    return -1;
}

static int compat_context_slot(struct net_interface *iface)
{
    int index = compat_context_find(iface);
    if (index >= 0) {
        return index;
    }
    for (unsigned int i = 0; i < compat_context_count; i++) {
        if (compat_context_unused(&compat_context_array()[i])) {
            return (int)i;
        }
    }
    return -1;
}

void ipxe_compat_bind_contexts(struct ipxe_compat_context *contexts, unsigned int count)
{
    if (contexts && count && count <= IPXE_COMPAT_MAX_CONTEXTS) {
        compat_contexts = contexts;
        compat_context_count = count;
    } else {
        compat_contexts = NULL;
        compat_context_count = 1;
    }
    memset(compat_context_array(), 0, compat_context_count * sizeof(*compat_contexts));
    compat_clear_fault();
    compat_current = -1;
}

void ipxe_compat_reset(void)
{
    memset(compat_context_array(), 0, compat_context_count * sizeof(*compat_contexts));
    compat_clear_fault();
    compat_current = -1;
}

void ipxe_compat_set_context(struct net_interface *iface)
{
    if (!compat_check_contexts(IPXE_COMPAT_OP_SET_CONTEXT)) {
        compat_current = -1;
        return;
    }
    int slot = compat_context_slot(iface);
    if (slot < 0) {
        compat_fault(IPXE_COMPAT_FAULT_CONTEXT_SLOT, IPXE_COMPAT_OP_SET_CONTEXT, -1, NULL, (uintptr_t)iface);
        compat_current = -1;
        return;
    }
    struct ipxe_compat_context *ctx = &compat_context_array()[slot];
    memset(ctx, 0, sizeof(*ctx));
    ctx->magic = IPXE_COMPAT_CONTEXT_MAGIC;
    ctx->iface = iface;
    ctx->tail_magic = IPXE_COMPAT_CONTEXT_TAIL_MAGIC;
    compat_current = slot;
}

void ipxe_compat_enter(struct net_interface *iface)
{
    if (!compat_check_contexts(IPXE_COMPAT_OP_ENTER)) {
        compat_current = -1;
        return;
    }
    int slot = compat_context_find(iface);
    if (slot >= 0) {
        compat_current = slot;
        return;
    }
    ipxe_compat_set_context(iface);
}

static bool compat_pool_init(void)
{
    struct ipxe_compat_context *ctx = compat_context();
    if (!ctx || !ctx->iface) {
        return false;
    }
    if (ctx->ready) {
        return true;
    }
    if (ctx->pool_failed) {
        return false;
    }
    uint32_t old_used = ctx->iface->arena.used;
    struct io_buffer *iob_block = net_arena_take(&ctx->iface->arena, IPXE_COMPAT_IOBUF_COUNT * sizeof(struct io_buffer), 16, &ctx->iob_off);
    uint8_t *data_block = iob_block ?
        net_arena_take(&ctx->iface->arena,
                       IPXE_COMPAT_IOBUF_COUNT * IPXE_COMPAT_IOBUF_SIZE,
                       4096, &ctx->data_off) : NULL;
    uint64_t data_phys = data_block ? net_arena_dma(&ctx->iface->arena, ctx->data_off) : 0;
    if (!iob_block || !data_block || !data_phys) {
        (void)net_arena_reset(&ctx->iface->arena, old_used);
        ctx->iob_off = 0;
        ctx->data_off = 0;
        ctx->pool_failed = true;
        return false;
    }
    memset(iob_block, 0, IPXE_COMPAT_IOBUF_COUNT * sizeof(struct io_buffer));
    for (unsigned int i = 0; i < IPXE_COMPAT_IOBUF_COUNT; i++) {
        uint8_t *data = data_block + i * IPXE_COMPAT_IOBUF_SIZE;
        iob_block[i].map.phys = data_phys + i * IPXE_COMPAT_IOBUF_SIZE;
        iob_block[i].map.offset = (uintptr_t)iob_block[i].map.phys - (uintptr_t)data;
    }
    ctx->used = 0;
    ctx->ready = true;
    return true;
}

int alloc_iob_checked(size_t len, struct io_buffer **out)
{
    struct ipxe_compat_context *ctx = compat_context();
    struct net_interface *iface = compat_iface_get();
    if (!ctx || !iface) {
        return -ENOMEM;
    }
    if (len < ETH_ZLEN) {
        len = ETH_ZLEN;
    }
    if (len > IPXE_COMPAT_IOBUF_SIZE || !compat_pool_init()) {
        return -ENOMEM;
    }
    struct io_buffer *iob_block = net_arena_cpu(&iface->arena, ctx->iob_off, IPXE_COMPAT_IOBUF_COUNT * sizeof(struct io_buffer));
    uint8_t *data_block = net_arena_cpu(&iface->arena, ctx->data_off, IPXE_COMPAT_IOBUF_COUNT * IPXE_COMPAT_IOBUF_SIZE);
    if (!iob_block || !data_block) {
        return -ENOMEM;
    }
    unsigned int i = 0;
    while (i < IPXE_COMPAT_IOBUF_COUNT && (ctx->used & (UINT64_C(1) << i))) {
        i++;
    }
    if (i == IPXE_COMPAT_IOBUF_COUNT) {
        return -ENOBUFS;
    }
    struct io_buffer *iob = &iob_block[i];
    uint8_t *data = data_block + i * IPXE_COMPAT_IOBUF_SIZE;
    iob->head = iob->data = data;
    iob->tail = data;
    iob->end = data + len;
    ctx->used |= UINT64_C(1) << i;
    *out = iob;
    return 0;
}

struct io_buffer *alloc_iob(size_t len)
{
    struct io_buffer *iob = NULL;
    return alloc_iob_checked(len, &iob) ? NULL : iob;
}

void free_iob(struct io_buffer *iobuf)
{
    if (!iobuf) {
        return;
    }
    for (unsigned int c = 0; c < compat_context_count; c++) {
        struct ipxe_compat_context *ctx = &compat_context_array()[c];
        if (compat_context_unused(ctx)) {
            continue;
        }
        if (ctx->magic != IPXE_COMPAT_CONTEXT_MAGIC) {
            compat_fault(IPXE_COMPAT_FAULT_CONTEXT_MAGIC, IPXE_COMPAT_OP_FREE, (int)c, ctx, (uintptr_t)iobuf);
            continue;
        }
        if (!ctx->ready || !ctx->iface) {
            continue;
        }
        struct io_buffer *iob_block = net_arena_cpu(&ctx->iface->arena, ctx->iob_off, IPXE_COMPAT_IOBUF_COUNT * sizeof(struct io_buffer));
        if (!iob_block) {
            continue;
        }
        uintptr_t base = (uintptr_t)iob_block;
        uintptr_t offset = (uintptr_t)iobuf - base;
        if ((uintptr_t)iobuf >= base &&
            offset < IPXE_COMPAT_IOBUF_COUNT * sizeof(struct io_buffer) &&
            offset % sizeof(struct io_buffer) == 0) {
            unsigned int i = (unsigned int)(offset / sizeof(struct io_buffer));
            if (!(ctx->used & (UINT64_C(1) << i))) {
                compat_fault(IPXE_COMPAT_FAULT_FREE_DOUBLE, IPXE_COMPAT_OP_FREE, (int)c, ctx, (uintptr_t)iobuf);
            } else {
                ctx->used &= ~(UINT64_C(1) << i);
            }
            return;
        }
    }
    int slot = compat_current;
    const struct ipxe_compat_context *ctx = NULL;
    if (slot >= 0 && (unsigned int)slot < compat_context_count) {
        ctx = &compat_context_array()[slot];
    }
    compat_fault(IPXE_COMPAT_FAULT_FREE_UNKNOWN, IPXE_COMPAT_OP_FREE, slot, ctx, (uintptr_t)iobuf);
}

void ipxe_compat_link_changed(struct net_device *netdev, bool up)
{
    struct net_interface *iface = netdev->iface;
    if (!iface) {
        return;
    }
    if (!up && !iface->target.neighbor_static) {
        /* A link drop may move the peer; resolve again once it is back.
         * A configured static neighbour is authoritative and survives the
         * flap. */
        __atomic_store_n(&iface->neighbor_valid, false, __ATOMIC_RELAXED);
    }
    net_link_event_changed(iface, up);
}

static void *compat_arena_alloc(net_arena_t *arena, size_t size, size_t align, uint32_t *offset)
{
    return net_arena_take(arena, size, align, offset);
}

struct net_device *alloc_etherdev(size_t priv_size)
{
    uint32_t offset;
    if (priv_size > SIZE_MAX - sizeof(struct net_device)) {
        return NULL;
    }
    size_t size = sizeof(struct net_device) + priv_size;

    struct net_interface *iface = compat_iface_get();
    if (!iface) {
        return NULL;
    }
    struct net_device *netdev = compat_arena_alloc(&iface->arena, size, 16, &offset);
    if (!netdev) {
        return NULL;
    }
    memset(netdev, 0, size);
    netdev->priv = netdev + 1;
    netdev->ll_addr = netdev->hw_addr;
    netdev->iface = iface;
    return netdev;
}

static bool tx_queue_depth(const struct net_device *netdev, unsigned int *depth)
{
    if (!netdev) {
        return false;
    }
    /* The unsigned difference handles counter wraparound; values larger than
     * the ring capacity still identify corrupt counters. */
    unsigned int count = netdev->tx_head - netdev->tx_tail;
    if (count > NETDEV_TX_QUEUE_LEN) {
        return false;
    }
    *depth = count;
    return true;
}

int netdev_tx_enqueue(struct net_device *netdev, struct io_buffer *iobuf)
{
    unsigned int depth;
    if (!iobuf) {
        return -EINVAL;
    }
    if (!tx_queue_depth(netdev, &depth)) {
        return -EIO;
    }
    if (depth >= NETDEV_TX_QUEUE_LEN) {
        return -ENOBUFS;
    }
    netdev->tx_queue[netdev->tx_head % NETDEV_TX_QUEUE_LEN] = iobuf;
    netdev->tx_head++;
    return 0;
}

static __ipxe_nonnull(1,2) bool netdev_tx_remove(struct net_device *netdev, struct io_buffer *iobuf)
{
    unsigned int count;
    if (!tx_queue_depth(netdev, &count)) {
        return false;
    }
    for (unsigned int i = 0; i < count; i++) {
        unsigned int index = (netdev->tx_tail + i) % NETDEV_TX_QUEUE_LEN;
        if (netdev->tx_queue[index] != iobuf) {
            continue;
        }
        unsigned int last = (netdev->tx_tail + count - 1) % NETDEV_TX_QUEUE_LEN;
        for (unsigned int j = i; j + 1 < count; j++) {
            unsigned int from = (netdev->tx_tail + j + 1) % NETDEV_TX_QUEUE_LEN;
            unsigned int to = (netdev->tx_tail + j) % NETDEV_TX_QUEUE_LEN;
            netdev->tx_queue[to] = netdev->tx_queue[from];
        }
        netdev->tx_head--;
        netdev->tx_queue[last] = NULL;
        return true;
    }
    return false;
}

void __ipxe_nonnull(1) netdev_tx_complete_next(struct net_device *netdev)
{
    unsigned int depth;
    if (!tx_queue_depth(netdev, &depth)) {
        return;
    }
    if (!depth) {
        return;
    }
    unsigned int index = netdev->tx_tail % NETDEV_TX_QUEUE_LEN;
    struct io_buffer *iobuf = netdev->tx_queue[index];
    netdev->tx_queue[index] = NULL;
    netdev->tx_tail++;
    free_iob(iobuf);
}

static void tx_remove_mismatch(struct net_device *netdev, struct io_buffer *iobuf)
{
    (void)netdev;
    struct ipxe_compat_context *ctx = compat_context();
    compat_fault(IPXE_COMPAT_FAULT_TX_UNQUEUED, IPXE_COMPAT_OP_TX, compat_current, ctx, (uintptr_t)iobuf);
}

void netdev_tx_complete(struct net_device *netdev, struct io_buffer *iobuf)
{
    if (!netdev_tx_remove(netdev, iobuf)) {
        tx_remove_mismatch(netdev, iobuf);
    }
    free_iob(iobuf);
}

void netdev_tx_reset(struct net_device *netdev)
{
    for (unsigned int i = 0; i < NETDEV_TX_QUEUE_LEN; i++) {
        struct io_buffer *iobuf = netdev->tx_queue[i];
        netdev->tx_queue[i] = NULL;
        if (iobuf) {
            free_iob(iobuf);
        }
    }
    netdev->tx_head = 0;
    netdev->tx_tail = 0;
}

#if CONFIG_NET_RX
bool netdev_rx_enabled(struct net_device *netdev)
{
    return netdev && netdev->iface && net_interface_rx_enabled(netdev->iface);
}

bool netdev_rx_poll_due(struct net_device *netdev)
{
    net_interface_t *n = netdev ? netdev->iface : NULL;
    if (!n || !net_interface_rx_enabled(n)) {
        return false;
    }
    return net_interface_rx_poll_due(n, net_now());
}
#endif

void netdev_rx(struct net_device *netdev, struct io_buffer *iobuf)
{
#if CONFIG_NET_RX
    if (netdev_rx_enabled(netdev)) {
        net_ethernet_receive(netdev->iface, iobuf->data, iob_len(iobuf));
    }
#else
    (void)netdev;
#endif
    free_iob(iobuf);
}

void netdev_rx_err(struct net_device *netdev, struct io_buffer *iobuf, int rc)
{
    (void)rc;
    if (netdev->iface && net_interface_rx_enabled(netdev->iface)) {
        net_counter_increment(&netdev->iface->rx_drops);
    }
    if (iobuf) {
        free_iob(iobuf);
    }
}

void *dma_alloc(struct dma_device *dma, struct dma_mapping *map, size_t len, size_t align)
{
    (void)dma;
    uint32_t offset;
    struct net_interface *iface = compat_iface_get();
    if (!iface) {
        return NULL;
    }
    uint32_t old_used = iface->arena.used;
    void *addr = compat_arena_alloc(&iface->arena, len, align, &offset);
    if (!addr) {
        return NULL;
    }
    uint64_t phys = net_arena_dma(&iface->arena, offset);
    if (!phys) {
        (void)net_arena_reset(&iface->arena, old_used);
        return NULL;
    }
    memset(addr, 0, len);
    map->phys = phys;
    map->offset = (uintptr_t)map->phys - (uintptr_t)addr;
    return addr;
}

void *malloc(size_t len)
{
    uint32_t offset;
    struct net_interface *iface = compat_iface_get();
    if (!iface || !len) {
        return NULL;
    }
    return compat_arena_alloc(&iface->arena, len, 16, &offset);
}

void *zalloc(size_t len)
{
    void *ptr = malloc(len);
    if (ptr) {
        memset(ptr, 0, len);
    }
    return ptr;
}

void *malloc_phys(size_t len, size_t align)
{
    uint32_t offset;
    struct net_interface *iface = compat_iface_get();
    struct ipxe_compat_context *ctx = compat_context();
    if (!iface || !ctx || !len || !align ||
        ctx->phys_count >= IPXE_COMPAT_PHYS_MAX) {
        return NULL;
    }
    uint32_t old_used = iface->arena.used;
    void *ptr = compat_arena_alloc(&iface->arena, len, align, &offset);
    if (!ptr) {
        return NULL;
    }
    uint64_t phys = net_arena_dma(&iface->arena, offset);
    if (!phys) {
        (void)net_arena_reset(&iface->arena, old_used);
        return NULL;
    }
    struct ipxe_compat_phys *entry = &ctx->phys[ctx->phys_count++];
    entry->ptr = ptr;
    entry->phys = phys;
    entry->len = len;
    return ptr;
}

typedef enum {
    COMPAT_DMA_OK,
    COMPAT_DMA_UNMAPPED,
    COMPAT_DMA_RANGE,
} compat_dma_result_t;

static __ipxe_nonnull(1) compat_dma_result_t compat_virt_to_bus(const volatile void *addr, size_t len, physaddr_t *phys)
{
    uintptr_t pointer = (uintptr_t)addr;
    if (len && len - 1 > UINTPTR_MAX - pointer) {
        return COMPAT_DMA_RANGE;
    }
    for (unsigned int c = 0; c < compat_context_count; c++) {
        struct ipxe_compat_context *ctx = &compat_context_array()[c];
        if (compat_context_unused(ctx)) {
            continue;
        }
        if (ctx->magic != IPXE_COMPAT_CONTEXT_MAGIC) {
            compat_fault(IPXE_COMPAT_FAULT_CONTEXT_MAGIC, IPXE_COMPAT_OP_MAP, (int)c, ctx, pointer);
            continue;
        }
        unsigned int phys_count = ctx->phys_count <= IPXE_COMPAT_PHYS_MAX ? ctx->phys_count : IPXE_COMPAT_PHYS_MAX;
        for (unsigned int i = 0; i < phys_count; i++) {
            uintptr_t base = (uintptr_t)ctx->phys[i].ptr;
            uint64_t offset;
            if (!ctx->phys[i].phys || pointer < base) {
                continue;
            }
            offset = pointer - base;
            if (offset < ctx->phys[i].len) {
                if (len > ctx->phys[i].len - offset || offset > UINT64_MAX - ctx->phys[i].phys) {
                    return COMPAT_DMA_RANGE;
                }
                *phys = ctx->phys[i].phys + offset;
                return COMPAT_DMA_OK;
            }
        }
        if (!ctx->ready || !ctx->iface) {
            continue;
        }
        uint8_t *data_block = net_arena_cpu(&ctx->iface->arena, ctx->data_off, IPXE_COMPAT_IOBUF_COUNT * IPXE_COMPAT_IOBUF_SIZE);
        if (!data_block) {
            continue;
        }
        uintptr_t base = (uintptr_t)data_block;
        size_t size = IPXE_COMPAT_IOBUF_COUNT * IPXE_COMPAT_IOBUF_SIZE;
        if (pointer >= base && pointer - base < size) {
            size_t offset = pointer - base;
            if (len > size - offset) {
                return COMPAT_DMA_RANGE;
            }
            uint64_t data_phys = net_arena_dma(&ctx->iface->arena, ctx->data_off);
            if (!data_phys) {
                return COMPAT_DMA_UNMAPPED;
            }
            if (offset > UINT64_MAX - data_phys) {
                return COMPAT_DMA_RANGE;
            }
            *phys = data_phys + offset;
            return COMPAT_DMA_OK;
        }
    }
    return COMPAT_DMA_UNMAPPED;
}

static void compat_dma_fault(compat_dma_result_t result, const volatile void *addr)
{
    int slot = compat_current;
    const struct ipxe_compat_context *ctx = NULL;
    if (slot >= 0 && (unsigned int)slot < compat_context_count) {
        ctx = &compat_context_array()[slot];
    }
    enum ipxe_compat_fault reason = result == COMPAT_DMA_RANGE ?
        IPXE_COMPAT_FAULT_DMA_RANGE : IPXE_COMPAT_FAULT_DMA_UNMAPPED;
    compat_fault(reason, IPXE_COMPAT_OP_MAP, slot, ctx, (uintptr_t)addr);
}

physaddr_t virt_to_bus(const volatile void *addr)
{
    physaddr_t phys;
    if (compat_virt_to_bus(addr, 1, &phys) == COMPAT_DMA_OK) {
        return phys;
    }
    compat_dma_fault(COMPAT_DMA_UNMAPPED, addr);
    return 0;
}

int dma_map(struct dma_device *dma, struct dma_mapping *map, void *addr, size_t len, int flags)
{
    (void)dma;
    (void)flags;
    physaddr_t phys;
    compat_dma_result_t result = compat_virt_to_bus(addr, len, &phys);
    if (result != COMPAT_DMA_OK || !phys) {
        compat_dma_fault(result == COMPAT_DMA_OK ? COMPAT_DMA_UNMAPPED : result, addr);
        return -ENOTSUP;
    }
    map->phys = phys;
    map->offset = (uintptr_t)phys - (uintptr_t)addr;
    return 0;
}

void * __ipxe_nonnull(1) pci_ioremap(struct pci_device *pci, unsigned long bus_addr, size_t len)
{
    if (!pci->iface || !len || len > UINT32_MAX) {
        return NULL;
    }
    for (unsigned i = 0; i < pci->iface->resources.bar_count; i++) {
        net_bar_t bar = pci->iface->resources.bars[i];
        if (bar.base & 1) {
            continue;
        }
        uint64_t offset = 0;
        if (bus_addr) {
            if (bus_addr < bar.base) {
                continue;
            }
            offset = bus_addr - bar.base;
        }
        if (offset > bar.size || len > bar.size - offset || offset > UINT32_MAX) {
            continue;
        }
        return (void *)net_mmio_map(&bar, (uint32_t)offset, (uint32_t)len);
    }
    return NULL;
}

uint8_t __ipxe_nonnull(1) pci_read_config8(struct pci_device *pci, unsigned int where)
{
    return pci_config_read8(COMPAT_PCI_BUS(pci), COMPAT_PCI_DEV(pci), COMPAT_PCI_FUNC(pci), where);
}

uint16_t __ipxe_nonnull(1) pci_read_config16(struct pci_device *pci, unsigned int where)
{
    return pci_config_read16(COMPAT_PCI_BUS(pci), COMPAT_PCI_DEV(pci), COMPAT_PCI_FUNC(pci), where);
}

uint32_t __ipxe_nonnull(1) pci_read_config32(struct pci_device *pci, unsigned int where)
{
    return pci_config_read32(COMPAT_PCI_BUS(pci), COMPAT_PCI_DEV(pci), COMPAT_PCI_FUNC(pci), where);
}

void __ipxe_nonnull(1) pci_write_config8(struct pci_device *pci, unsigned int where, uint8_t value)
{
    pci_config_write8(COMPAT_PCI_BUS(pci), COMPAT_PCI_DEV(pci), COMPAT_PCI_FUNC(pci), where, value);
}

void __ipxe_nonnull(1) pci_write_config16(struct pci_device *pci, unsigned int where, uint16_t value)
{
    pci_config_write16(COMPAT_PCI_BUS(pci), COMPAT_PCI_DEV(pci), COMPAT_PCI_FUNC(pci), where, value);
}

void __ipxe_nonnull(1) pci_write_config32(struct pci_device *pci, unsigned int where, uint32_t value)
{
    pci_config_write32(COMPAT_PCI_BUS(pci), COMPAT_PCI_DEV(pci), COMPAT_PCI_FUNC(pci), where, value);
}

void __ipxe_nonnull(1) adjust_pci_device(struct pci_device *pci)
{
    uint16_t command = pci_read_config16(pci, PCI_COMMAND);
    command |= PCI_COMMAND_MEM | PCI_COMMAND_MASTER;
    pci_write_config16(pci, PCI_COMMAND, command);
}

unsigned int pci_find_capability(struct pci_device *pci, unsigned int cap)
{
    if (!pci->iface) {
        return 0;
    }
    unsigned int count = pci->iface->resources.cap_count;
    if (count > NET_PCI_STORED_CAPS) {
        count = NET_PCI_STORED_CAPS;
    }
    for (unsigned i = 0; i < count; i++) {
        if (pci->iface->resources.caps[i].kind == cap) {
            return pci->iface->resources.caps[i].base;
        }
    }
    return 0;
}

static __ipxe_nonnull(1) const net_bar_t *pci_resource_bar(struct pci_device *pci, unsigned int reg)
{
    unsigned int index;
    if (reg == PCI_BASE_ADDRESS_0) {
        index = 0;
    } else if (reg == PCI_BASE_ADDRESS_2) {
        index = 2;
    } else if (reg == PCI_BASE_ADDRESS_4) {
        index = 4;
    } else {
        return NULL;
    }
    if (!pci->iface) {
        return NULL;
    }
    for (unsigned i = 0; i < pci->iface->resources.bar_count; i++) {
        const net_bar_t *bar = &pci->iface->resources.bars[i];
        if (!(bar->base & 1) && bar->index == index) {
            return bar;
        }
    }
    return NULL;
}

unsigned long pci_bar_start(struct pci_device *pci, unsigned int reg)
{
    if (pci->membase && reg == PCI_BASE_ADDRESS_0) {
        return pci->membase;
    }
    const net_bar_t *bar = pci_resource_bar(pci, reg);
    return bar ? bar->base : 0;
}

unsigned long pci_bar_size(struct pci_device *pci, unsigned int reg)
{
    const net_bar_t *bar = pci_resource_bar(pci, reg);
    return bar ? bar->size : 0;
}
