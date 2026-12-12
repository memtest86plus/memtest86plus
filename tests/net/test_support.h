// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_TEST_SUPPORT_H
#define NET_TEST_SUPPORT_H
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core.h"
#include "netconsole.h"
#define TEST_BUDGET_FITS(driver_bytes, budget) \
    (((((driver_bytes) + sizeof(net_interface_t) + sizeof(net_queue_t) + (NET_ARENA_ALIGN - 1)) & ~(NET_ARENA_ALIGN - 1)) + NET_ARENA_ALIGN) <= (budget))
void test_reset(void);
#endif
