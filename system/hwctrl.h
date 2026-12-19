// SPDX-License-Identifier: GPL-2.0
#ifndef HWCTRL_H
#define HWCTRL_H
/**
 * \file
 *
 * Provides miscellaneous hardware control functions.
 *
 *//*
 * Copyright (C) 2020-2022 Martin Whitaker.
 */

/**
 * Initialises the hardware control interface.
 */
void hwctrl_init(void);

#if defined(__aarch64__)
/**
 * Stops a firmware-armed watchdog described in the device tree (currently
 * Apple's) before it resets the machine. Call after fdt_init().
 */
void hwctrl_disable_watchdog(void);
#endif

/**
 * Reboots the machine.
 */
void reboot(void);

/**
 * Turns off the floppy motor.
 */
void floppy_off();

/**
 * Disables the screen cursor.
 */
void cursor_off();

#endif // HWCTRL_H
