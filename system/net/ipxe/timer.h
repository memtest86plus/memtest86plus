// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_TIMER_H
#define IPXE_TIMER_H
#include <stdint.h>
#include <unistd.h>
#include "../time.h"

#define TICKS_PER_SEC 1000

static inline void mdelay(unsigned int ms) {
    usleep(ms * 1000);
}
static inline void udelay(unsigned int us) {
    usleep(us);
}
static inline unsigned long currticks(void) {
    return (unsigned long)net_now();
}
#endif
