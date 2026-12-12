// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_IOBUF_H
#define IPXE_IOBUF_H
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <ipxe/compiler.h>
#include <ipxe/list.h>
#include <ipxe/dma.h>

struct io_buffer {
    struct list_head list;
    struct dma_mapping map;
    void *head;
    void *data;
    void *tail;
    void *end;
};

static inline __ipxe_nonnull(1) void iob_populate(struct io_buffer *iobuf, void *data, size_t len, size_t max_len) {
    iobuf->head = iobuf->data = data;
    iobuf->tail = (uint8_t *)data + len;
    iobuf->end = (uint8_t *)data + max_len;
}
static inline __ipxe_nonnull(1) void *iob_put(struct io_buffer *iobuf, size_t len) {
    assert(len <= (size_t)((uint8_t *)iobuf->end - (uint8_t *)iobuf->tail));
    void *old = iobuf->tail;
    iobuf->tail = (uint8_t *)iobuf->tail + len;
    return old;
}
static inline __ipxe_nonnull(1) void *iob_pull(struct io_buffer *iobuf, size_t len) {
    assert(len <= (size_t)((uint8_t *)iobuf->tail - (uint8_t *)iobuf->data));
    iobuf->data = (uint8_t *)iobuf->data + len;
    return iobuf->data;
}
static inline __ipxe_nonnull(1) void *iob_push(struct io_buffer *iobuf, size_t len) {
    assert(len <= (size_t)((uint8_t *)iobuf->data - (uint8_t *)iobuf->head));
    iobuf->data = (uint8_t *)iobuf->data - len;
    return iobuf->data;
}
static inline __ipxe_nonnull(1) void *iob_reserve(struct io_buffer *iobuf, size_t len) {
    assert(len <= (size_t)((uint8_t *)iobuf->end - (uint8_t *)iobuf->tail));
    iobuf->data = (uint8_t *)iobuf->data + len;
    iobuf->tail = (uint8_t *)iobuf->tail + len;
    return iobuf->data;
}
static inline __ipxe_nonnull(1) void iob_unput(struct io_buffer *iobuf, size_t len) {
    assert(len <= (size_t)((uint8_t *)iobuf->tail - (uint8_t *)iobuf->data));
    iobuf->tail = (uint8_t *)iobuf->tail - len;
}
static inline __ipxe_nonnull(1) void iob_pad(struct io_buffer *iobuf, size_t min_len) {
    size_t len = (size_t)((uint8_t *)iobuf->tail - (uint8_t *)iobuf->data);
    if (len < min_len) {
        size_t pad = min_len - len;
        assert(pad <= (size_t)((uint8_t *)iobuf->end - (uint8_t *)iobuf->tail));
        memset(iobuf->tail, 0, pad);
        iobuf->tail = (uint8_t *)iobuf->tail + pad;
    }
}
static inline __ipxe_nonnull(1) void iob_empty(struct io_buffer *iobuf) {
    iobuf->tail = iobuf->data;
}
static inline __ipxe_nonnull(1) size_t iob_len(struct io_buffer *iobuf) {
    return (size_t)((uint8_t *)iobuf->tail - (uint8_t *)iobuf->data);
}
static inline __ipxe_nonnull(1) int iob_map_tx(struct io_buffer *iobuf, struct dma_device *dma) {
    return dma_map(dma, &iobuf->map, iobuf->data, iob_len(iobuf), DMA_TX);
}
static inline __ipxe_nonnull(1) size_t iob_headroom(struct io_buffer *iobuf) {
    return (size_t)((uint8_t *)iobuf->data - (uint8_t *)iobuf->head);
}
static inline __ipxe_nonnull(1) size_t iob_tailroom(struct io_buffer *iobuf) {
    return (size_t)((uint8_t *)iobuf->end - (uint8_t *)iobuf->tail);
}
static inline __ipxe_nonnull(1) physaddr_t iob_dma(struct io_buffer *iobuf) {
    return dma(&iobuf->map, iobuf->data);
}

struct io_buffer *alloc_iob(size_t len);
void free_iob(struct io_buffer *iobuf);
static inline struct io_buffer *alloc_rx_iob(size_t len, struct dma_device *dma) {
    (void)dma;
    return alloc_iob(len);
}
static inline void free_rx_iob(struct io_buffer *iobuf) {
    free_iob(iobuf);
}

#endif
