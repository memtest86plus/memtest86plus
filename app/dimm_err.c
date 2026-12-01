// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester.

#include <stdbool.h>
#include <stdint.h>

#include "memctrl.h"
#include "spd.h"

#include "dimm_err.h"

#ifdef DIMM_DIAG
#include "error.h"
#include "print.h"
#endif

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static uint64_t slot_errors[MAX_SPD_SLOT];

// Errors known to be in one of two modules: counted on both, and once in the total.
static uint64_t slot_suspect[MAX_SPD_SLOT];
static uint64_t ambiguous;

#ifdef DIMM_DIAG
#define DIAG_LOG_SIZE   8

typedef struct {
    uint64_t    pa;
    bool        decoded;
    dram_loc_t  loc;
} diag_log_t;

static diag_log_t   diag_log[DIAG_LOG_SIZE];
static uint32_t     diag_log_count;
static uint64_t     diag_fail_pa[4];
static uint32_t     diag_fail_count;
#endif

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void dimm_err_init(void)
{
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        slot_errors[slot]  = 0;
        slot_suspect[slot] = 0;
    }
    ambiguous = 0;
}

void dimm_err_insert(uint64_t pa)
{
    dram_loc_t loc;

#ifdef DIMM_DIAG
    diag_log_t *entry = &diag_log[diag_log_count++ % DIAG_LOG_SIZE];
    entry->pa      = pa;
    entry->decoded = memctrl_decode_addr(pa, &entry->loc);
    if (!entry->decoded) {
        diag_fail_pa[diag_fail_count++ % 4] = pa;
    }
#endif
    if (!memctrl_decode_addr(pa, &loc)) {
        return;
    }
    if (loc.dimm != DRAM_DIMM_ANY) {
        if (loc.slot < MAX_SPD_SLOT) {
            slot_errors[loc.slot]++;
        }
        return;
    }
    ambiguous++;
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        if (loc.slot_mask & (1 << slot)) {
            slot_suspect[slot]++;
        }
    }
}

uint64_t dimm_err_slot_errors(int slot)
{
    return (slot >= 0 && slot < MAX_SPD_SLOT) ? slot_errors[slot] : 0;
}

uint64_t dimm_err_slot_suspect(int slot)
{
    return (slot >= 0 && slot < MAX_SPD_SLOT) ? slot_suspect[slot] : 0;
}

uint64_t dimm_err_ambiguous(void)
{
    return ambiguous;
}

#ifdef DIMM_DIAG
static int diag_put64(int row, int col, uint64_t value)
{
    col = printf(row, col, "%08x", (uintptr_t)(uint32_t)(value >> 32));
    return printf(row, col, "%08x", (uintptr_t)(uint32_t)value);
}

void dimm_err_diag_page(void)
{
    int row = 2;
    uint64_t exact = 0;

    prints(row++, 0, "slot addr       exact     suspect");
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        if (!spd_slot_cache[slot].isValid) {
            continue;
        }
        exact += slot_errors[slot];
        printf(row++, 0, "%i    0x%x %11u %11u", slot, (uintptr_t)(0x50 + slot), (uintptr_t)slot_errors[slot],
               (uintptr_t)slot_suspect[slot]);
    }
    row++;
    printf(row++, 0, "Errors: total %u, exact %u, in a pair %u, not attributed %u", (uintptr_t)error_count,
           (uintptr_t)exact, (uintptr_t)ambiguous,
           (uintptr_t)((error_count > exact + ambiguous) ? error_count - exact - ambiguous : 0));
    printf(row++, 0, "Decoder: %s", memctrl_decode_status());
    printf(row++, 0, "Decode calls: %u, not decoded: %u, the last ones:", (uintptr_t)diag_log_count,
           (uintptr_t)diag_fail_count);
    int col = 0;
    for (uint32_t i = 0; i < 4 && i < diag_fail_count; i++) {
        col = diag_put64(row, col, diag_fail_pa[(diag_fail_count - 1 - i) % 4]) + 1;
    }
    row += 2;
    prints(row++, 0, "Last decoded addresses (newest first):");
    prints(row++, 0, "physical address  MC ch DIMM slot");
    for (uint32_t i = 0; i < DIAG_LOG_SIZE && i < diag_log_count; i++) {
        const diag_log_t *entry = &diag_log[(diag_log_count - 1 - i) % DIAG_LOG_SIZE];
        col = diag_put64(row, 0, entry->pa);
        if (!entry->decoded) {
            prints(row++, col, "  not decoded");
        } else if (entry->loc.dimm == DRAM_DIMM_ANY) {
            printf(row++, col, "  %i  %i  any  %i+", (int)entry->loc.mc, (int)entry->loc.ch, (int)entry->loc.slot);
        } else {
            printf(row++, col, "  %i  %i  %i    %i", (int)entry->loc.mc, (int)entry->loc.ch, (int)entry->loc.dimm,
                   (int)entry->loc.slot);
        }
    }
}
#endif
