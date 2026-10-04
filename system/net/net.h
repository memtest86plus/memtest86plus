// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef CONFIG_NETWORKING
#define CONFIG_NETWORKING 0
#endif

/* Keep configuration conditionals at this public boundary. */
#if CONFIG_NETWORKING
void net_prepare(void);
#else
static inline void net_prepare(void)
{
}
#endif

#endif
