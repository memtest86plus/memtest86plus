// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) access to the memory modules' Serial Presence Detect
// (SPD) data.
//
// We don't read the modules' SPD devices ourselves. The firmware has already
// done that, and on machines whose memory is attached directly to the CPU it
// puts what it read in the device tree, as an "spd" property of a node for
// each module. We take a module's slot number to be its position in the
// device tree.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display.h"
#include "spd.h"

#include "dtscan.h"
#include "fdt.h"

#include "i2c_x86.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// The smallest amount of SPD data that is worth looking at.

#define MIN_SPD_SIZE    256

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static const uint8_t    *spd_data[MAX_SPD_SLOT];
static uint32_t         spd_size[MAX_SPD_SLOT];

static int              num_spd_slots = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static bool str_equal(const char *s1, const char *s2)
{
    while (*s1 != '\0' && *s1 == *s2) {
        s1++;
        s2++;
    }
    return *s1 == *s2;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void spd_scan_device_tree(const void *fdt)
{
    num_spd_slots = 0;

    if (!fdt_is_valid(fdt)) {
        return;
    }

    fdt_walk_t walk;
    fdt_begin(&walk, fdt);

    int depth = 0;
    while (num_spd_slots < MAX_SPD_SLOT) {
        switch (fdt_next(&walk)) {
          case FDT_ITEM_BEGIN_NODE:
            depth++;
            break;
          case FDT_ITEM_PROPERTY:
            if (str_equal(walk.name, "spd") && walk.size >= MIN_SPD_SIZE) {
                spd_data[num_spd_slots] = walk.data;
                spd_size[num_spd_slots] = walk.size;
                num_spd_slots++;
            }
            break;
          case FDT_ITEM_END_NODE:
            depth--;
            if (depth <= 0) {
                return;
            }
            break;
          default:
            return;
        }
    }
}

uint8_t get_spd(uint8_t slot_idx, uint16_t spd_adr)
{
    if (slot_idx >= num_spd_slots) {
        return 0xFF;
    }
    // Bytes the firmware didn't give us read as zero, which is the value
    // unused SPD bytes have.
    if (spd_adr >= spd_size[slot_idx]) {
        return 0;
    }
    return spd_data[slot_idx][spd_adr];
}

int print_spd_startup_info(void)
{
    uint8_t spd_line_idx = 0;

    spd_info curspd;

    for (uint8_t spdidx = 0; spdidx < MAX_SPD_SLOT; spdidx++) {
        parse_spd(&curspd, spdidx);

        ram_slot_info[spdidx].slot_idx = spdidx;
        ram_slot_info[spdidx].isPopulated = curspd.isValid;
        ram_slot_info[spdidx].hasTempSensor = false;

        spd_slot_cache[spdidx] = curspd;

        if (!curspd.isValid) {
            continue;
        }

        ram_slot_info[spdidx].display_idx = spd_line_idx;

        if (spd_line_idx == 0) {
            prints(ROW_SPD-2, 0, "Memory SPD Information");
            prints(ROW_SPD-1, 0, "----------------------");
        }

        print_spdi(curspd, ROW_SPD+spd_line_idx);
        spd_line_idx++;
    }

    // The firmware can tell us the modules' temperatures, if we can work out
    // which of its sensors is for which module.
    if (temp_match_memory_sensors(spd_line_idx)) {
        for (uint8_t spdidx = 0; spdidx < MAX_SPD_SLOT; spdidx++) {
            ram_slot_info[spdidx].hasTempSensor = ram_slot_info[spdidx].isPopulated;
        }
    }

    return spd_line_idx;
}
