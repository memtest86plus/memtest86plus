// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) temperature reporting.
//
// The temperatures are measured by the On Chip Controller (OCC), which runs
// independently of us. The firmware lists the OCC's sensors in the device
// tree, as nodes below /ibm,opal/sensors, and reads them for us. There is a
// sensor for each CPU core: we report the hottest.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dtscan.h"
#include "fdt.h"
#include "opal.h"

#include "temperature.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define MAX_CORE_SENSORS    64

// The tree depth of the sensor nodes.

#define DEPTH_SENSOR        3

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

float cpu_temp_offset = 0;

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static uint32_t core_sensor[MAX_CORE_SENSORS];

static int      num_core_sensors = 0;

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

static bool str_starts_with(const char *s, const char *prefix)
{
    while (*prefix != '\0' && *s == *prefix) {
        s++;
        prefix++;
    }
    return *prefix == '\0';
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void temp_scan_device_tree(const void *fdt)
{
    num_core_sensors = 0;

    if (!fdt_is_valid(fdt)) {
        return;
    }

    fdt_walk_t walk;
    fdt_begin(&walk, fdt);

    // Whether the nodes we are within, at each depth, are on the path to
    // the sensor nodes, and what we know about the current sensor node.
    bool on_path[DEPTH_SENSOR] = { false, false, false };
    bool is_core_temp = false;
    bool has_handle   = false;
    uint32_t handle   = 0;

    int depth = -1;
    while (true) {
        switch (fdt_next(&walk)) {
          case FDT_ITEM_BEGIN_NODE:
            depth++;
            if (depth == 0) {
                on_path[0] = true;
            } else if (depth == 1) {
                on_path[1] = str_equal(walk.name, "ibm,opal");
            } else if (depth == 2) {
                on_path[2] = on_path[1] && str_equal(walk.name, "sensors");
            } else if (depth == DEPTH_SENSOR) {
                is_core_temp = on_path[2] && str_starts_with(walk.name, "core-temp@");
                has_handle   = false;
            }
            break;
          case FDT_ITEM_PROPERTY:
            if (depth == DEPTH_SENSOR && is_core_temp && str_equal(walk.name, "sensor-data") && walk.size == 4) {
                handle     = fdt_read32(walk.data);
                has_handle = true;
            }
            break;
          case FDT_ITEM_END_NODE:
            if (depth == DEPTH_SENSOR && is_core_temp && has_handle && num_core_sensors < MAX_CORE_SENSORS) {
                core_sensor[num_core_sensors++] = handle;
            }
            if (depth == DEPTH_SENSOR) {
                is_core_temp = false;
            }
            depth--;
            if (depth < 0) {
                return;
            }
            break;
          default:
            return;
        }
    }
}

void cpu_temp_init(void)
{
    // The sensors were found by the platform set-up code.
}

int get_cpu_temp(void)
{
    int  max_temp = 0;
    bool valid    = false;

    for (int i = 0; i < num_core_sensors; i++) {
        uint32_t temp;
        // A core that is in a deep idle state has no reading.
        if (opal_sensor_read(core_sensor[i], &temp) && temp > 0 && temp < 200) {
            if (!valid || (int)temp > max_temp) {
                max_temp = temp;
            }
            valid = true;
        }
    }
    return valid ? max_temp : TEMP_INVALID;
}

int get_ram_temp(uint8_t slot __attribute__((unused)))
{
    return TEMP_INVALID;
}
