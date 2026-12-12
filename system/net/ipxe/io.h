// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_IO_H
#define IPXE_IO_H
#include <stdint.h>
#include <ipxe/compiler.h>
#include "../io.h"

static inline uint8_t readb(const volatile void *addr) {
    return net_read8((uintptr_t)addr);
}
static inline void writeb(uint8_t value, volatile void *addr) {
    net_write8((uintptr_t)addr, value);
}
static inline uint16_t readw(const volatile void *addr) {
    return net_read16((uintptr_t)addr);
}
static inline void writew(uint16_t value, volatile void *addr) {
    net_write16((uintptr_t)addr, value);
}
static inline uint32_t readl(const volatile void *addr) {
    return net_read32((uintptr_t)addr);
}
static inline void writel(uint32_t value, volatile void *addr) {
    net_write32((uintptr_t)addr, value);
}
static inline uint64_t readq(const volatile void *addr) {
    return *(const volatile uint64_t *)addr;
}
static inline void writeq(uint64_t value, volatile void *addr) {
    *(volatile uint64_t *)addr = value;
}
static inline void wmb(void) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
}
static inline void rmb(void) {
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
}
static inline void iounmap(const volatile void *addr) {
    (void)addr;
}
static inline physaddr_t virt_to_phys(const volatile void *addr) {
    return (physaddr_t)(uintptr_t)addr;
}
physaddr_t virt_to_bus(const volatile void *addr) __ipxe_nonnull(1);
#endif
