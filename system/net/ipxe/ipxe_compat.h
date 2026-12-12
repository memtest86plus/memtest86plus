// SPDX-License-Identifier: GPL-2.0-only
#ifndef MEMTEST_IPXE_COMPAT_H
#define MEMTEST_IPXE_COMPAT_H

#include <ipxe/compiler.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../net.h"

struct net_interface;
struct io_buffer;

#if CONFIG_NET_RX
#define IPXE_COMPAT_IOBUF_COUNT 40
#else
#define IPXE_COMPAT_IOBUF_COUNT 32
#endif
#define IPXE_COMPAT_IOBUF_SIZE  2048
_Static_assert(IPXE_COMPAT_IOBUF_COUNT > 0 && IPXE_COMPAT_IOBUF_COUNT <= 64,
               "compat iobuf bitmap fits in uint64_t");
#define IPXE_COMPAT_PHYS_MAX 4
#define IPXE_COMPAT_MAX_CONTEXTS 4
#define IPXE_COMPAT_CONTEXT_MAGIC 0x49505845u
#define IPXE_COMPAT_CONTEXT_TAIL_MAGIC 0x49505845u

enum ipxe_compat_fault {
    IPXE_COMPAT_FAULT_NONE = 0,
    IPXE_COMPAT_FAULT_FREE_UNKNOWN,
    IPXE_COMPAT_FAULT_FREE_DOUBLE,
    IPXE_COMPAT_FAULT_CONTEXT_MAGIC,
    IPXE_COMPAT_FAULT_CONTEXT_TAIL_MAGIC,
    IPXE_COMPAT_FAULT_CONTEXT_PHYS,
    IPXE_COMPAT_FAULT_TX_UNQUEUED,
    IPXE_COMPAT_FAULT_DMA_UNMAPPED,
    IPXE_COMPAT_FAULT_DMA_RANGE,
    IPXE_COMPAT_FAULT_CONTEXT_SLOT,
};

enum ipxe_compat_fault_op {
    IPXE_COMPAT_OP_NONE = 0,
    IPXE_COMPAT_OP_FREE,
    IPXE_COMPAT_OP_MAP,
    IPXE_COMPAT_OP_ENTER,
    IPXE_COMPAT_OP_VALIDATE,
    IPXE_COMPAT_OP_SET_CONTEXT,
    IPXE_COMPAT_OP_TX,
};

struct ipxe_compat_fault_detail {
    enum ipxe_compat_fault reason;
    enum ipxe_compat_fault_op operation;
    int slot;
    int current;
    unsigned int count;
    uint32_t magic;
    uint32_t expected_magic;
    uint32_t tail_magic;
    uint32_t expected_tail_magic;
    uintptr_t iface;
    uintptr_t address;
};

struct ipxe_compat_phys {
    void *ptr;
    uint64_t phys;
    size_t len;
};

struct ipxe_compat_context {
    uint32_t magic;
    struct net_interface *iface;
    uint32_t iob_off;
    uint32_t data_off;
    uint64_t used;
    uint8_t ready;
    uint8_t pool_failed;
    uint8_t phys_count;
    struct ipxe_compat_phys phys[IPXE_COMPAT_PHYS_MAX];
    uint32_t tail_magic;
};

int alloc_iob_checked(size_t len, struct io_buffer **out);
void ipxe_compat_bind_contexts(struct ipxe_compat_context *contexts, unsigned int count);
void ipxe_compat_reset(void);
void ipxe_compat_enter(struct net_interface *iface);
void ipxe_compat_set_context(struct net_interface *iface) __ipxe_nonnull(1);
void ipxe_compat_validate(void);
bool ipxe_compat_faulted(void);
bool ipxe_compat_pool_failed(void);
enum ipxe_compat_fault ipxe_compat_fault_reason(void);
void ipxe_compat_fault_detail(struct ipxe_compat_fault_detail *detail);

#endif
