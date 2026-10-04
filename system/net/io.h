// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_IO_H
#define NET_IO_H

#include <stdint.h>

#ifdef NET_HOSTED

uint32_t net_read32(uintptr_t address);
uint16_t net_read16(uintptr_t address);
uint8_t net_read8(uintptr_t address);
void net_write32(uintptr_t address, uint32_t value);
void net_write16(uintptr_t address, uint16_t value);
void net_write8(uintptr_t address, uint8_t value);

#else

static inline uint32_t net_read32(uintptr_t a)
{
    uint32_t v = *(volatile uint32_t *)a;
    __asm__ volatile("" ::: "memory");
    return v;
}

static inline uint16_t net_read16(uintptr_t a)
{
    uint16_t v = *(volatile uint16_t *)a;
    __asm__ volatile("" ::: "memory");
    return v;
}

static inline uint8_t net_read8(uintptr_t a)
{
    uint8_t v = *(volatile uint8_t *)a;
    __asm__ volatile("" ::: "memory");
    return v;
}

static inline void net_write32(uintptr_t a, uint32_t v)
{
    __asm__ volatile("" ::: "memory");
    *(volatile uint32_t *)a = v;
}

static inline void net_write16(uintptr_t a, uint16_t v)
{
    __asm__ volatile("" ::: "memory");
    *(volatile uint16_t *)a = v;
}

static inline void net_write8(uintptr_t a, uint8_t v)
{
    __asm__ volatile("" ::: "memory");
    *(volatile uint8_t *)a = v;
}
#endif

#endif
