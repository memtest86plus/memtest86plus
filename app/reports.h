// SPDX-License-Identifier: GPL-2.0
#ifndef REPORTS_H
#define REPORTS_H
/**
 * \file
 *
 * Provides the ability to save test results to a FAT32-formatted USB drive
 * and to emit complete machine-parseable MTLOG records to enabled sinks.
 *
 *//*
 * Copyright (C) 2026 Sam Demeulemeester.
 */

#include "test.h"

/**
 * Searches for a USB mass storage device, mounts its FAT32 filesystem,
 * formats the current test results, and writes them to a file.
 * Displays status messages in the popup area during the operation.
 */
void save_results_to_usb(void);

/**
 * Emits the start banner when a serial or network log sink is configured.
 */
void log_start(void);

/**
 * Emits the system information block (DMI, IMC, SPD) and enables the
 * periodic log output. Call when the first real test run starts.
 */
void log_run_start(void);

typedef enum { LOG_PASS_START, LOG_PASS_END, LOG_TEST_START, LOG_TEST_END } log_event_t;

/**
 * Emits a pass/test lifecycle event.
 */
void log_event(log_event_t event);

/**
 * Emits the NUMA wave-binding event. Called by CPU 0 at WAVE_BIND.
 */
void log_wave_bind(int wave, unsigned int num_contexts);

/**
 * Emits the terminal status of a NUMA context at a wave boundary.
 */
void log_context_end(int wave, int context, int domain, int status);

/**
 * Emits a progress line at most every LOG_INTERVAL seconds.
 * Call once per test tick; also counts ticks for the progress percentages.
 */
void log_tick(void);

/* Emits completion and gives active transports a bounded final drain. */
void log_complete(void);

/**
 * Emits an error detail line (at most one per test).
 */
void log_error(const char *type, testword_t page, testword_t offset, testword_t expect, testword_t actual);

#endif // REPORTS_H
