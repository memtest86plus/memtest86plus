// SPDX-License-Identifier: GPL-2.0
#ifndef DISPLAY_H
#define DISPLAY_H
/**
 * \file
 *
 * Provides (macro) functions that implement the UI display.
 * All knowledge about the display layout is encapsulated here.
 *
 *//*
 * Copyright (C) 2020-2022 Martin Whitaker.
 * Copyright (C) 2004-2025 Sam Demeulemeester.
 */

#include <stdbool.h>

#include "screen.h"

#include "print.h"
#include "string.h"

#include "test.h"

#define ROW_TITLE       0                   // title, CPU model

// Left panel rows.
#define ROW_CPU_CLK     1
#define ROW_L1_CACHE    2
#define ROW_L2_CACHE    3
#define ROW_L3_CACHE    4
#define ROW_MEMORY      5
#define ROW_CPU         7                   // topology, threading
#define ROW_USING       8                   // RAM timings or active cores

// Right panel rows.
#define ROW_PASS        1
#define ROW_TEST        2
#define ROW_TEST_NAME   3
#define ROW_TESTING     4
#define ROW_PATTERN     5
#define ROW_STATUS      7                   // run time, status, spinner
#define ROW_COUNTS      8                   // pass and error counts

#define COL_TOPO        5
#define COL_SIZE        9                   // cache and memory sizes
#define COL_SPEED       18                  // cache and memory speeds, CPU temperature
#define COL_INFO_END    27                  // last column of the left panel
#define COL_PERCENT     34
#define COL_TEST        39                  // progress bars and test details
#define COL_TESTING_END (SCREEN_WIDTH - 7)  // the paging / NUMA mode follows

#define ROW_SPD         13
#define ROW_DMI         23

#define ROW_MESSAGE_T   10
#define ROW_MESSAGE_B   (SCREEN_HEIGHT - 2)

#define ROW_SCROLL_T    (ROW_MESSAGE_T + 2)
#define ROW_SCROLL_B    (SCREEN_HEIGHT - 2)

#define ROW_FOOTER      (SCREEN_HEIGHT - 1)
#define COL_FOOTER_MSG  58
#define FOOTER_KEYS     ROW_FOOTER, 0, ROW_FOOTER, COL_FOOTER_MSG - 1

// Origin and size of the pop-up window.
#define POP_R           3
#define POP_C           21

#define POP_W           38
#define POP_H           18

#define POP_LAST_R      (POP_R + POP_H - 1)
#define POP_LAST_C      (POP_C + POP_W - 1)

#define POP_REGION      POP_R, POP_C, POP_LAST_R, POP_LAST_C

#define POP_LM          (POP_C + 3)         // left margin
#define POP_LI          (POP_C + 5)         // list indent

#define BAR_LENGTH      40

#define ERROR_LIMIT     UINT64_C(999999999999)

#define TEMP_LEN(t) ((t) < 0 ? ((t) <= -10 ? 3 : 2) : ((t) >= 100 ? 3 : (t) >= 10 ? 2 : 1))

typedef enum {
    DISPLAY_MODE_NA,
    DISPLAY_MODE_SPD,
    DISPLAY_MODE_IMC
} display_mode_t;

/**
 * The colours of a theme.
 */
typedef struct {
    screen_colour_t background;
    screen_colour_t foreground;
    screen_colour_t title_background;
    screen_colour_t title_foreground;
    screen_colour_t footer_background;
    screen_colour_t footer_foreground;
    screen_colour_t popup_background;
    screen_colour_t popup_foreground;
} screen_palette_t;

// Prints at (row, col), then clears what is left of the previous text up to last_col.
#define print_line(row, col, last_col, ...) \
    do { \
        int print_end = printf(row, col, __VA_ARGS__); \
        clear_screen_region(row, print_end, row, last_col); \
    } while (0)

#define display_cpu_model(str) \
    prints(ROW_TITLE, 30, str)

#define display_cpu_clk(freq) \
    printf(ROW_CPU_CLK, 10, "%iMHz", freq)

// Right-aligned on column 26: the padding of the first number overwrites the previous text.
#define display_cpu_temperature(actual_cpu_temp, max_cpu_temp) \
    printf(ROW_CPU_CLK, COL_SPEED, "%*i/%i%cC", 6 - TEMP_LEN(max_cpu_temp), actual_cpu_temp, max_cpu_temp, 0xF8)

#define display_cpu_addr_mode(str) \
    prints(ROW_TESTING, 75, str)

#define display_numa_mode(active) \
    prints(ROW_TESTING, 74, (active) ? "[NUMA]" : "      ")

#define display_l1_cache_size(size) \
    printf(ROW_L1_CACHE, COL_SIZE, "%6kB", (uintptr_t)(size))

#define display_l2_cache_size(size) \
    printf(ROW_L2_CACHE, COL_SIZE, "%6kB", (uintptr_t)(size))

#define display_l3_cache_size(size) \
    printf(ROW_L3_CACHE, COL_SIZE, "%6kB", (uintptr_t)(size))

#define display_memory_size(size) \
    printf(ROW_MEMORY, COL_SIZE, "%6kB", (uintptr_t)(size))

#define display_l1_cache_speed(speed) \
    printf(ROW_L1_CACHE, COL_SPEED, "%S6kB/s", (uintptr_t)(speed))

#define display_l2_cache_speed(speed) \
    printf(ROW_L2_CACHE, COL_SPEED, "%S6kB/s", (uintptr_t)(speed))

#define display_l3_cache_speed(speed) \
    printf(ROW_L3_CACHE, COL_SPEED, "%S6kB/s", (uintptr_t)(speed))

#define display_ram_speed(speed) \
    printf(ROW_MEMORY, COL_SPEED, "%S6kB/s", (uintptr_t)(speed))

#define display_ram_temperature(ram_temp, idx) \
    printf(idx+ROW_SPD, SCREEN_WIDTH-4, "%i%cC", ram_temp, 0xF8);

#define display_status(status) \
    prints(ROW_STATUS, 68, status)

#define display_threading(nb, mode) \
    print_line(ROW_CPU, 31, 41, "%uT (%s)", nb, mode)

#define display_threading_disabled() \
    print_line(ROW_CPU, 31, 41, "Disabled")

#define display_cpu_topo_hybrid(num_pcores, num_ecores, num_threads) \
    print_line(ROW_CPU, COL_TOPO, 25, "%uP+%uE-Cores (%uT)", num_pcores, num_ecores, num_threads)

#define display_cpu_topo_hybrid_short(num_threads) \
    printf(ROW_CPU, COL_TOPO, "%u Threads (Hybrid)", num_threads)

#define display_cpu_topo_multi_socket(num_sockets, num_cores, num_threads) \
    printf(ROW_CPU, COL_TOPO, "%uS / %uC / %uT", num_sockets, num_cores, num_threads)

#define display_cpu_topo( num_cores, num_threads) \
    printf(ROW_CPU, COL_TOPO, "%u Cores %u Threads", num_cores, num_threads)

#define display_cpu_topo_short( num_cores, num_threads) \
    printf(ROW_CPU, COL_TOPO, "%u Cores (%uT)",  num_cores, num_threads)

#define display_spec_mode(mode) \
    prints(ROW_USING, 0, mode);

#define display_spec_ddr5(freq, type, cl, cl_dec, rcd, rp, ras) \
    printf(ROW_USING, 5, "%s-%u / CAS %u%s-%u-%u-%u", \
                type, freq, cl, cl_dec?".5":"", rcd, rp, ras);

#define display_spec_ddr(freq, type, cl, cl_dec, rcd, rp, ras) \
    printf(ROW_USING, 5, "%uMHz (%s-%u) CAS %u%s-%u-%u-%u", \
                freq / 2, type, freq, cl, cl_dec?".5":"", rcd, rp, ras);

#define display_spec_sdr(freq, type, cl, rcd, rp, ras) \
    printf(ROW_USING, 5, "%uMHz (%s PC%u) CAS %u-%u-%u-%u", \
                freq, type, freq, cl, rcd, rp, ras);

#define display_active_cpu(cpu_num) \
    prints(ROW_USING, 7, "Core #"); \
    printi(ROW_USING, 13, cpu_num, 3, false, true)

#define display_all_active() \
    prints(ROW_USING, 7, "All Cores")

#define display_spinner(spin_state) \
    printc(ROW_STATUS, 77, spin_state)

#define display_pass_percentage(pct) \
    printi(ROW_PASS, COL_PERCENT, pct, 3, false, false)

#define display_pass_bar(length) \
    while (length > pass_bar_length) {                      \
        printc(ROW_PASS, COL_TEST + pass_bar_length, 0xfe); \
        pass_bar_length++;                                  \
    }

#define display_test_percentage(pct) \
    printi(ROW_TEST, COL_PERCENT, pct, 3, false, false)

#define display_test_bar(length) \
    while (length > test_bar_length) {                      \
        printc(ROW_TEST, COL_TEST + test_bar_length, 0xfe); \
        test_bar_length++;                                  \
    }

#define display_test_number(number) \
    printi(ROW_TEST_NAME, 36, number, 2, false, true)

#define display_test_description(str) \
    prints(ROW_TEST_NAME, COL_TEST, str)

#define display_test_addresses(pb, pe, total) \
    print_line(ROW_TESTING, COL_TEST, COL_TESTING_END, "%kB - %kB [%kB of %kB]", pb, pe, (pe) - (pb), total)

#define display_test_stage_description(...) \
    print_line(ROW_TESTING, COL_TEST, COL_TESTING_END, __VA_ARGS__)

#define display_test_pattern_name(str) \
    print_line(ROW_PATTERN, COL_TEST, SCREEN_WIDTH - 1, "%s", str)

#define display_test_pattern_value(pattern) \
    print_line(ROW_PATTERN, COL_TEST, SCREEN_WIDTH - 1, "0x%0*x", TESTWORD_DIGITS, pattern)

#define display_test_pattern_values(pattern, offset) \
    print_line(ROW_PATTERN, COL_TEST, SCREEN_WIDTH - 1, "0x%0*x - %i", TESTWORD_DIGITS, pattern, offset)

#define display_run_time(hours, mins, secs) \
    printf(ROW_STATUS, 50, "%2i:%02i:%02i", hours, mins, secs)

#define display_pass_count(count) \
    printi(ROW_COUNTS, 51, count, 0, false, true)

#define display_err_count_without_ecc(count) \
    printi(ROW_COUNTS, 68, count, 0, false, true)

#define display_err_count_with_ecc(count_err, count_ecc) \
    { \
        printi(ROW_COUNTS, 62, count_err, 0, false, true); \
        printi(ROW_COUNTS, 74, count_ecc, 0, false, true); \
    }

#define clear_message_area() \
    { \
        clear_screen_region(ROW_MESSAGE_T, 0, ROW_MESSAGE_B, SCREEN_WIDTH - 1); \
        scroll_message_row = ROW_SCROLL_T - 1; \
    }

#define display_pinned_message(row, col, ...) \
    printf(ROW_MESSAGE_T + row, col, __VA_ARGS__)

#define display_scrolled_message(col, ...) \
    printf(scroll_message_row, col, __VA_ARGS__)

#define display_notice(str) \
    prints(ROW_MESSAGE_T + 8, (SCREEN_WIDTH - strlen(str)) / 2, str)

#define display_notice_with_args(length, ...) \
    printf(ROW_MESSAGE_T + 8, (SCREEN_WIDTH - length) / 2, __VA_ARGS__)

#define display_footer_message(str) \
    { \
        set_foreground_colour(palette.footer_foreground);  \
        prints(ROW_FOOTER, COL_FOOTER_MSG, str);  \
        set_foreground_colour(palette.foreground); \
    }

#define trace(my_cpu, ...) \
    if (enable_trace) do_trace(my_cpu, __VA_ARGS__)

#define display_msr_failed_flag() \
    printc(ROW_TITLE, SCREEN_WIDTH - 1, '*');

extern int scroll_message_row;

extern uint64_t run_start_time;

extern display_mode_t display_mode;

extern screen_palette_t palette;

extern bool fail_banner_dismissed;

void display_init(void);

void display_cpu_topology(void);

void post_display_init(void);

void display_start_run(void);

void display_start_pass(void);

void display_start_test(void);

void display_error_count(void);

void display_temperature(void);

void display_big_status(bool pass);

void restore_big_status(void);

/**
 * Shows the result of a completed pass: the graphical result page if it is
 * available, else the PASS/FAIL banner.
 */
void display_pass_result(bool pass);

void check_input(void);

/**
 * Resets the UI ownership to context 0, at each wave binding.
 */
void display_reset_ui_owner(void);

/**
 * Updates the run time and spinner and runs the once-per-second UI and error updates.
 */
void update_timed_ui(void);

/**
 * The test and pass progress ticks (ticks_per_test and ticks_per_pass are the final values).
 */
extern int test_ticks;
extern int pass_ticks;

/**
 * Counts one test and pass progress tick and renders both bars.
 */
void display_progress_tick(void);

/**
 * NUMA Testing line: the active/total job count and the pages tested in this stage.
 */
void display_test_addresses_numa(void);

/**
 * NUMA: the number of bound execution contexts still testing windows.
 */
unsigned int numa_active_jobs(void);

void set_scroll_lock(bool enabled);

void toggle_scroll_lock(void);

void scroll(void);

void do_tick(int my_cpu);

void do_trace(int my_cpu, const char *fmt, ...);

#endif // DISPLAY_H
