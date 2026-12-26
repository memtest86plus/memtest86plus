// SPDX-License-Identifier: GPL-2.0
#ifndef HWCTRL_H
#define HWCTRL_H

#include <stdbool.h>
#include <stdint.h>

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

/**
 * Stores data in a non-volatile UEFI variable. Destroys the test window and
 * device mappings, so the caller must reboot afterwards. All other CPUs must
 * be idle. Returns false if there is no UEFI or the firmware refused.
 */
bool nvram_store(const void *data, uintptr_t size);

#endif // HWCTRL_H
