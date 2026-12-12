// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_DMA_H
#define NET_DMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../memsize.h"

#define NET_IOMMU_MAX_UNITS 8

typedef struct {
    uint64_t physical;
    uintptr_t cpu;
    uint32_t size, used;
} net_arena_t;

typedef enum {
    NET_IOMMU_NONE = 0,
    NET_IOMMU_INTEL,
    NET_IOMMU_AMD,
} net_iommu_kind_t;

typedef struct {
    bool valid;                          /* table parsed successfully */
    net_iommu_kind_t kind;               /* which register layout the units use */
    uint8_t unit_count;                  /* number of remapping units found */
    uint64_t units[NET_IOMMU_MAX_UNITS]; /* MMIO register base of each unit */
} net_iommu_t;

/* Verify ACPI DMAR/IVRS and describe the remapping units. */
bool net_dma_platform_safe(net_iommu_t *desc);

/* Pure table parsers (no ACPI globals); exposed for hosted tests. */
bool net_dmar_parse(const uint8_t *table, uint32_t length, net_iommu_t *desc);
bool net_ivrs_parse(const uint8_t *table, uint32_t length, net_iommu_t *desc);

/* The alignment must be a compile-time power of two of at least one page. */
#define NET_ARENA_ALIGN_CHECK(alignment) \
    ((void)sizeof(struct { int : -!!(((alignment) < PAGE_SIZE) || \
        (((alignment) & ((alignment) - 1)) != 0)); }))

/* Callers must use net_arena_create(): NET_ARENA_ALIGN_CHECK enforces the
 * alignment at compile time, and the implementation does not repeat it. */
bool net_arena_create_impl(net_arena_t *arena, size_t size, size_t alignment);
#define net_arena_create(arena, size, alignment) \
    (NET_ARENA_ALIGN_CHECK(alignment), \
     net_arena_create_impl((arena), (size), (alignment)))
/* Reserve an aligned region, write its offset, and return its CPU address. */
void *net_arena_take(net_arena_t *arena, size_t size, size_t alignment, uint32_t *offset);
bool net_arena_reset(net_arena_t *arena, uint32_t used);
void *net_arena_cpu(const net_arena_t *arena, uint32_t offset, size_t size);
uint64_t net_arena_dma(const net_arena_t *arena, uint32_t offset);

static inline void net_dma_publish(void)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static inline void net_dma_acquire(void)
{
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
}

#endif
