// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_RETRY_H
#define IPXE_RETRY_H
#include <stdbool.h>
#include <stdint.h>
#include <ipxe/refcnt.h>

struct retry_timer {
    /* memtest86+ adaptation: no movable timer callbacks in permanent state. */
#if 0
    void (*expired)(struct retry_timer *timer, int over);
#endif
    struct refcnt *refcnt;
    bool running;
};

static inline void timer_init(struct retry_timer *timer,
                              struct refcnt *refcnt) {
    timer->refcnt = refcnt;
    timer->running = false;
}
static inline void start_timer_fixed(struct retry_timer *timer, unsigned long timeout) {
    (void)timeout;
    timer->running = true;
}
static inline void stop_timer(struct retry_timer *timer) {
    timer->running = false;
}
static inline bool timer_running(struct retry_timer *timer) {
    return timer->running;
}

#endif
