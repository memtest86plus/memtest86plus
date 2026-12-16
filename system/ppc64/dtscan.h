// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_DTSCAN_H
#define PPC64_DTSCAN_H
/**
 * \file
 *
 * Provides the functions that collect information from the device tree for
 * the parts of the program that report on the hardware. Each is called once,
 * on the boot CPU, by the platform set-up code. The device tree stays in
 * memory, so they may keep pointers into it.
 */

#include <stdbool.h>

/**
 * Finds the memory modules' Serial Presence Detect data, which the firmware
 * reads from the modules and puts in the device tree.
 */
void spd_scan_device_tree(const void *fdt);

/**
 * Finds the firmware's temperature sensors.
 */
void temp_scan_device_tree(const void *fdt);

/**
 * Matches the memory temperature sensors up with the given number of memory
 * modules. There is a sensor for every position a module could be in, and
 * nothing that says which position a module is in. So this only succeeds if
 * the number of sensors that have a reading is the number of modules, when
 * we take them to be in the same order. Returns true on success, after which
 * get_ram_temp() can be used.
 */
bool temp_match_memory_sensors(int num_modules);

#endif // PPC64_DTSCAN_H
