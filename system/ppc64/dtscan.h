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

/**
 * Finds the memory modules' Serial Presence Detect data, which the firmware
 * reads from the modules and puts in the device tree.
 */
void spd_scan_device_tree(const void *fdt);

/**
 * Finds the firmware's temperature sensors.
 */
void temp_scan_device_tree(const void *fdt);

#endif // PPC64_DTSCAN_H
