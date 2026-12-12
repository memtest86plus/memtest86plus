// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_MALLOC_H
#define IPXE_MALLOC_H
#include <stddef.h>

void *malloc(size_t len);
void *zalloc(size_t len);
void *malloc_phys(size_t len, size_t align);
/* Arena memory is reclaimed by net_arena_reset(), not per allocation. */
static inline void free(void *ptr) {
    (void)ptr;
}
/* Arena memory is reclaimed by net_arena_reset(), not per allocation. */
static inline void free_phys(void *ptr, size_t len) {
    (void)ptr;
    (void)len;
}

#endif
