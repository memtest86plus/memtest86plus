// SPDX-License-Identifier: GPL-2.0-only

#include "memory.h"
#include "../pmem.h"
#include "../memsize.h"
#include "../../lib/string.h"

static pm_map_t snapshot[MAX_MEM_SEGMENTS];
static int snapshot_size = -1;

/* Save the current map into the single boot-time checkpoint.  The networking
 * preparation path is single-threaded, and callers that need nested rollback
 * restore this checkpoint and reapply any ranges that must survive. */
bool net_memory_save(void)
{
    if (pm_map_size > MAX_MEM_SEGMENTS) {
        return false;
    }
    snapshot_size = pm_map_size;
    memcpy(snapshot, pm_map, (size_t)snapshot_size * sizeof snapshot[0]);
    return true;
}

/* Restoring leaves the checkpoint intact so an outer rollback can still use it
 * after a failed sub-transaction restored and reapplied earlier exclusions. */
void net_memory_restore(void)
{
    if (snapshot_size < 0) {
        return;
    }
    memcpy(pm_map, snapshot, (size_t)snapshot_size * sizeof snapshot[0]);
    pm_map_size = snapshot_size;
}

/* Split one existing map segment against [first,last), returning up to two
 * pieces in forward order; invalid segments yield no pieces. */
static int exclude_segment(uintptr_t start, uintptr_t end,
                           uint64_t first, uint64_t last,
                           pm_map_t pieces[2])
{
    if (start >= end) {
        return 0;
    }
    if (end <= first || start >= last) {
        pieces[0] = (pm_map_t){start, end};
        return 1;
    }
    int count = 0;
    if (start < first) {
        pieces[count++] = (pm_map_t){start, (uintptr_t)first};
    }
    if (end > last) {
        pieces[count++] = (pm_map_t){(uintptr_t)last, end};
    }
    return count;
}

bool net_memory_exclude(uint64_t base, uint64_t size)
{
    if (!size || size - 1 > UINT64_MAX - base) {
        return false;
    }
    uint64_t first = base >> PAGE_SHIFT;
    uint64_t last_page = (base + size - 1) >> PAGE_SHIFT;
    /* Check before incrementing so a target with a narrow uintptr_t cannot
     * wrap last to zero and turn an exclusion into a no-op. */
    if (first > UINTPTR_MAX || last_page >= UINTPTR_MAX) {
        return false;
    }
    uint64_t last = last_page + 1;
    int originals = pm_map_size;
    /* Validate the raw and merged result counts first so failure leaves the
     * map untouched. */
    unsigned raw = 0, merged = 0;
    bool has_last = false;
    uintptr_t last_end = 0;
    bool splits = false;
    for (int i = 0; i < originals; i++) {
        pm_map_t pieces[2];
        int count = exclude_segment(pm_map[i].start, pm_map[i].end, first, last, pieces);
        if (count == 2) {
            splits = true;
        }
        for (int j = 0; j < count; j++) {
            if (raw == MAX_MEM_SEGMENTS) {
                return false;
            }
            raw++;
            if (has_last && last_end == pieces[j].start) {
                last_end = pieces[j].end;
                continue;
            }
            if (merged == MAX_MEM_SEGMENTS) {
                return false;
            }
            merged++;
            has_last = true;
            last_end = pieces[j].end;
        }
    }
    /* Don't leave the application without RAM (many callers use the last segment). */
    if (!merged) {
        return false;
    }
    if (splits && originals == MAX_MEM_SEGMENTS) {
        /* Conservative: a split may need one temporary slot before a later segment removes itself. */
        return false;
    }
    int w = 0;
    has_last = false;
    last_end = 0;
    int delta = 0;
    for (int i = 0; i < originals; i++) {
        int idx = i + delta;
        uintptr_t start = pm_map[idx].start, end = pm_map[idx].end;
        pm_map_t pieces[2];
        int count = exclude_segment(start, end, first, last, pieces);
        for (int j = 0; j < count; j++) {
            if (has_last && last_end == pieces[j].start) {
                pm_map[w - 1].end = pieces[j].end;
                last_end = pieces[j].end;
                continue;
            }
            if (w > idx) {
                /* Splitting the current segment needs one more slot than the
                 * already-consumed originals; shift the unread tail once. */
                for (int k = originals - 1 + delta; k > idx; k--) {
                    pm_map[k + 1] = pm_map[k];
                }
                delta++;
            }
            pm_map[w++] = pieces[j];
            has_last = true;
            last_end = pieces[j].end;
        }
    }
    pm_map_size = w;
    return true;
}

bool net_memory_exclude_ranges(const uint64_t *bases, const uint64_t *sizes, unsigned count)
{
    if (count && (!bases || !sizes)) {
        return false;
    }
    if (!net_memory_save()) {
        return false;
    }
    for (unsigned i = 0; i < count; i++) {
        if (!net_memory_exclude(bases[i], sizes[i])) {
            net_memory_restore();
            return false;
        }
    }
    return true;
}
