// SPDX-License-Identifier: GPL-2.0
#ifndef DIMM_ERR_H
#define DIMM_ERR_H
/**
 * \file
 *
 * Provides functions for recording errors per DIMM slot, using the memory
 * controller address decoder.
 *
 *//*
 * Copyright (C) 2026 Sam Demeulemeester.
 */

#include <stdbool.h>
#include <stdint.h>

#include "smbios.h"
#include "spd.h"

/**
 * The name shown for an error that is not attributed to a module.
 */
#define DIMM_NAME_NONE  "N/A"

/**
 * The number of rows of the per-module error list (see dimm_err_row()).
 */
#define DIMM_ERR_ROWS   (2 * MAX_SPD_SLOT + 1)

/**
 * Initialises the per-DIMM error record and the module names.
 */
void dimm_err_init(void);

/**
 * Attributes an error at physical address pa to its DIMM slot. Returns the
 * name ("A2", "#2", "A1/2" or DIMM_NAME_NONE), or NULL without a decoder.
 */
const char *dimm_err_insert(uint64_t pa);

/**
 * Gives the name and error count of a row of the per-module error list.
 * Returns false if the row is not used.
 */
bool dimm_err_row(int row, const char **name, uint64_t *count);

/**
 * Returns the number of errors attributed to an SPD slot (spd_slot_cache[]
 * index).
 */
uint64_t dimm_err_slot_errors(int slot);

/**
 * Returns the number of errors known to be in this SPD slot or in the other
 * module of its channel.
 */
uint64_t dimm_err_slot_suspect(int slot);

/**
 * Returns the number of errors attributed to a pair of modules rather than
 * to one.
 */
uint64_t dimm_err_ambiguous(void);

/**
 * Gives the board marking ("A1") of a socket (3 characters). Returns false if
 * there is none. Call check_board_names() first.
 */
bool board_name(const dmi_slot_info_t *dmi, char *name);

/**
 * Returns true if every socket has a board marking and no two are the same.
 */
bool check_board_names(void);

#ifdef DIMM_DIAG
/* Prints diagnostics page 3 (error counters and last decodes) from screen row 2. */
void dimm_err_diag_page(void);
#endif

#endif // DIMM_ERR_H
