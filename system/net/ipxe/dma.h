// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_DMA_H
#define IPXE_DMA_H
#include <stddef.h>
#include <stdint.h>
#include <ipxe/compiler.h>
#include <ipxe/io.h>

struct dma_mapping {
    physaddr_t phys;
    uintptr_t offset;
};

struct dma_device {
    physaddr_t mask;
};

#define DMA_TX 0x01
#define DMA_RX 0x02
#define DMA_BI (DMA_TX | DMA_RX)

void *dma_alloc(struct dma_device *dma, struct dma_mapping *map, size_t len, size_t align) __ipxe_nonnull(2);
/* Arena memory is reclaimed by net_arena_reset(), not per allocation. */
static inline void dma_free(struct dma_mapping *map, void *addr, size_t len) {
    (void)map;
    (void)addr;
    (void)len;
}

int dma_map(struct dma_device *dma, struct dma_mapping *map,
            void *addr, size_t len, int flags) __ipxe_nonnull(2,3);
static inline __ipxe_nonnull(1) void dma_unmap(struct dma_mapping *map, size_t len) {
    (void)map; (void)len;
}
static inline __ipxe_nonnull(1,2) physaddr_t dma(const struct dma_mapping *map, const void *addr) {
    return (physaddr_t)((uintptr_t)addr + map->offset);
}
static inline __ipxe_nonnull(1) void dma_set_mask_64bit(struct dma_device *dma) {
    dma->mask = ~(physaddr_t)0;
}
#endif
