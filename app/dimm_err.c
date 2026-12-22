// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester.

#include <stdbool.h>
#include <stdint.h>

#include "cpuinfo.h"
#include "memctrl.h"
#include "smbios.h"
#include "spd.h"

#include "ctype.h"
#include "string.h"

#include "error.h"

#include "dimm_err.h"

#ifdef DIMM_DIAG
#include "print.h"
#endif

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static uint64_t slot_errors[MAX_SPD_SLOT];

// Errors known to be in one of two modules: counted on both, and once in the total.
static uint64_t slot_suspect[MAX_SPD_SLOT];
static uint64_t ambiguous;

// Built at each run start: the APs that report errors only read them.
static char     slot_name[MAX_SPD_SLOT][3];
static char     pair_name[MAX_SPD_SLOT][5];     // at the pair's first slot

static int      first_dimm;     // first socket number in Intel names
static int      channel_rule;   // ARL letter: 0 = same, 1 = swapped, -1 = n/a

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
// Private Functions
//------------------------------------------------------------------------------

// Compares the start of the board manufacturer name (SMBIOS), given in upper case.
static bool board_vendor(const char *start)
{
    const char *vendor, *product;

    get_smbios_board_info(&vendor, &product);
    if (vendor == NULL) {
        return false;
    }
    while (*start != '\0') {
        if (toupper(*vendor++) != *start++) {
            return false;
        }
    }
    return true;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

// Sockets named by channel and DIMM number only. Forms: "DIMM 1" in bank
// "CHANNEL A", "[ControllerN-]ChannelA-DIMM1", "DIMMB2".
bool board_name(const dmi_slot_info_t *dmi, char *name)
{
    const char *str = dmi->locator;
    int len = strlen(dmi->bank);
    int controller = -1;
    int first = 0;

    name[0] = '\0';
    if (strncmp(str, "Controller", 10) == 0 && str[10] >= '0' && str[10] <= '9' && str[11] == '-') {
        controller = str[10] - '0';
        str += 12;
    }
    if (strncmp(str, "Channel", 7) == 0 && str[7] != '\0' && str[8] == '-') {
        name[0] = str[7] + ((controller > 0) ? controller : 0);
        first = first_dimm;
        str += 9;
        if (channel_rule < 0) {
            return false;
        }
        if (channel_rule > 0 && (name[0] == 'A' || name[0] == 'B')) {
            name[0] ^= 'A' ^ 'B';
        }
    }
    if (strncmp(str, "DIMM", 4) != 0) {
        return false;
    }
    const char *digit = str + ((str[4] == ' ') ? 5 : 4);
    if (name[0] == '\0' && digit[0] >= 'A' && digit[0] <= 'Z') {
        name[0] = *digit++;
        first = 1;
    } else if (name[0] == '\0' && controller >= 0) {
        name[0] = 'A' + controller;
        first = first_dimm;
    }
    if (digit[0] < '0' || digit[0] > '8' || digit[1] != '\0') {
        return false;
    }
    if (name[0] == '\0') {
        while (len > 0 && dmi->bank[len - 1] == ' ') {
            len--;
        }
        if (len < 9 || strncmp(dmi->bank + len - 9, "CHANNEL ", 8) != 0) {
            return false;
        }
        name[0] = dmi->bank[len - 1];
    }
    if (name[0] < 'A' || name[0] > 'Z') {
        return false;
    }
    name[1] = digit[0] + 1 - first;
    name[2] = '\0';
    return true;
}

bool check_board_names(void)
{
    char name[MAX_DMI_MEM_DEVICES][3];
    bool zero = false;

    // LGA1851 ChannelB: A1/A2 on ASUS, ASRock; B1/B2 on Gigabyte, MSI, Biostar.
    channel_rule = 0;
    if (imc.family == IMC_ARL) {
        if (board_vendor("ASUS") || board_vendor("ASROCK")) {
            channel_rule = 1;
        } else if (!board_vendor("GIGABYTE") && !board_vendor("MICRO-STAR") && !board_vendor("MSI")
                   && !board_vendor("BIOSTAR")) {
            channel_rule = -1;
        }
    }

    first_dimm = 0;
    for (int i = 0; i < dmi_num_slots; i++) {
        if (!board_name(&dmi_slot_info[i], name[i])) {
            return false;
        }
        zero |= (name[i][1] == '1');
        for (int j = 0; j < i; j++) {
            if (name[i][0] == name[j][0] && name[i][1] == name[j][1]) {
                return false;
            }
        }
    }
    // The Intel names count from 1 on some boards: no socket has the number 0.
    first_dimm = zero ? 0 : 1;
    return dmi_num_slots > 0;
}

void dimm_err_init(void)
{
    bool board_names = check_board_names();

    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        slot_errors[slot]  = 0;
        slot_suspect[slot] = 0;

        int dmi = smbios_spd_slot_dmi(slot);
        if (!board_names || dmi < 0) {
            slot_name[slot][0] = '#';
            slot_name[slot][1] = '0' + slot;
        } else {
            board_name(&dmi_slot_info[dmi], slot_name[slot]);
        }
        pair_name[slot][0] = '\0';
    }
    ambiguous = 0;
}

const char *dimm_err_insert(uint64_t pa)
{
    dram_loc_t loc;
    int first = -1;

#ifdef DIMM_DIAG
    diag_log_t *entry = &diag_log[diag_log_count++ % DIAG_LOG_SIZE];
    entry->pa      = pa;
    entry->decoded = memctrl_decode_addr(pa, &entry->loc);
    if (!entry->decoded) {
        diag_fail_pa[diag_fail_count++ % 4] = pa;
    }
#endif
    if (!memctrl_decode_addr(pa, &loc)) {
        return memctrl_decode_on() ? DIMM_NAME_NONE : NULL;
    }
    if (loc.dimm != DRAM_DIMM_ANY) {
        if (loc.slot >= MAX_SPD_SLOT) {
            return DIMM_NAME_NONE;
        }
        slot_errors[loc.slot]++;
        return slot_name[loc.slot];
    }
    ambiguous++;
    for (int slot = 0; slot < MAX_SPD_SLOT; slot++) {
        if (loc.slot_mask & (1 << slot)) {
            slot_suspect[slot]++;
            if (first < 0) {
                first = slot;
                continue;
            }
            // "A1" + "A2" -> "A1/2", slot numbers if the letters differ.
            bool same = (slot_name[first][0] == slot_name[slot][0]);
            pair_name[first][0] = same ? slot_name[first][0] : '#';
            pair_name[first][1] = same ? slot_name[first][1] : '0' + first;
            pair_name[first][2] = '/';
            pair_name[first][3] = same ? slot_name[slot][1] : '0' + slot;
        }
    }
    return pair_name[first];
}

bool dimm_err_row(int row, const char **name, uint64_t *count)
{
    int slot = row / 2;

    if (slot == MAX_SPD_SLOT) {
        *name  = DIMM_NAME_NONE;
        *count = error_count - ambiguous;
        for (int i = 0; i < MAX_SPD_SLOT; i++) {
            *count -= slot_errors[i];
        }
        return *count > 0;
    }
    if (row % 2 != 0) {
        *name  = pair_name[slot];
        *count = slot_suspect[slot];
        return pair_name[slot][0] != '\0';
    }
    // A pair stands for its two modules.
    *name  = slot_name[slot];
    *count = slot_errors[slot];
    return spd_slot_cache[slot].isValid && (slot_errors[slot] > 0 || slot_suspect[slot] == 0);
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
