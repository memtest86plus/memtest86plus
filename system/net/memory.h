// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_MEMORY_H
#define NET_MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../pmem.h"

/* All-or-nothing exclusion in page units; never changes physical capacity. */
bool net_memory_exclude(uint64_t base, uint64_t size);

/* Save and restore the map through the single static boot-time checkpoint.
 * The networking stack is single-threaded during boot, so one snapshot avoids
 * multi-kilobyte caller stack arrays.  Restoring leaves the checkpoint intact
 * so an outer rollback can still restore it after reapplying earlier ranges. */
bool net_memory_save(void);
void net_memory_restore(void);

/* Exclude several ranges atomically: on failure pm_map is left untouched.
 * On success the last entry exclusion leaves a restorable snapshot. */
bool net_memory_exclude_ranges(const uint64_t *bases, const uint64_t *sizes, unsigned count);

#endif
