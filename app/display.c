// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2020-2022 Martin Whitaker.
// Copyright (C) 2004-2025 Sam Demeulemeester.

#include <stdbool.h>
#include <stdint.h>

#include "cpuid.h"
#include "cpulocal.h"
#include "cpuinfo.h"
#include "hwctrl.h"
#include "i2c_x86.h"
#include "io.h"
#include "keyboard.h"
#include "memctrl.h"
#include "serial.h"
#include "pmem.h"
#include "smbios.h"
#include "smp.h"
#include "spd.h"
#include "temperature.h"
#include "tsc.h"

#include "barrier.h"
#include "spinlock.h"

#include "config.h"
#include "error.h"
#include "result_page.h"
#ifdef DIMM_DIAG
#include "dimm_err.h"
#include "unistd.h"
#endif
#include "build_version.h"

#include "tests.h"

#include "display.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define POP_STAT_R       12
#define POP_STAT_C       18

#define POP_STAT_W       44
#define POP_STAT_H       11

#define POP_STAT_LAST_R  (POP_STAT_R + POP_STAT_H - 1)
#define POP_STAT_LAST_C  (POP_STAT_C + POP_STAT_W - 1)

#define POP_STATUS_REGION  POP_STAT_R, POP_STAT_C, POP_STAT_LAST_R, POP_STAT_LAST_C

#define SPINNER_PERIOD  100     // milliseconds

#define NUM_SPIN_STATES 4

static const char spin_state[NUM_SPIN_STATES] = { '|', '/', '-', '\\' };

static const char cpu_mode_str[3][4] = { "PAR", "SEQ", "RR " };

// Indexed by dark_mode.
static const screen_palette_t palettes[2] = {
    {
        .background        = BLUE,
        .foreground        = WHITE,
        .title_background  = WHITE,
        .title_foreground  = BLACK,
        .footer_background = WHITE,
        .footer_foreground = BLUE,
        .popup_background  = BLACK,
        .popup_foreground  = WHITE
    },
    {
        .background        = BLACK,
        .foreground        = WHITE,
        .title_background  = WHITE,
        .title_foreground  = BLACK,
        .footer_background = WHITE,
        .footer_foreground = BLACK,
        .popup_background  = WHITE,
        .popup_foreground  = BLACK
    }
};

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static bool scroll_lock = false;
static bool scroll_wait = false;

static bool screen_off = false; // blanked by the F12 theme cycle

static int spin_idx = 0;        // current spinner position

int pass_ticks = 0;             // current value (ticks_per_pass is final value)
int test_ticks = 0;             // current value (ticks_per_test is final value)

static int pass_bar_length = 0; // currently displayed length
static int test_bar_length = 0; // currently displayed length

static uint64_t next_spin_time = 0; // TSC time stamp

static int prev_sec = -1;               // previous second
static bool timed_update_done = false;  // update cycle status

static bool big_status_displayed = false;

static int scroll_lock_col = 43;
static uint16_t popup_status_save_buffer[POP_STAT_W * POP_STAT_H];

// The context owning the once-per-second UI (see ui_owner_is()).
static int ui_owner_context = 0;

void display_reset_ui_owner(void)
{
    __atomic_store_n(&ui_owner_context, 0, __ATOMIC_RELAXED);
}

//------------------------------------------------------------------------------
// Variables
//------------------------------------------------------------------------------

int scroll_message_row;

uint64_t run_start_time = 0; // TSC time stamp

int max_cpu_temp = TEMP_INVALID;

display_mode_t display_mode = DISPLAY_MODE_NA;

screen_palette_t palette;   // set by display_init()

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// The board manufacturer and product name, centred.
static void display_dmi_mb(const char *vendor, const char *product)
{
    int col = SCREEN_WIDTH / 2 - (int)(strlen(vendor) + strlen(product)) / 2;
    col = prints(ROW_DMI, col, vendor);
    prints(ROW_DMI, col + 1, product);
}

// The right of the footer: version, hash and architecture. Also removes a footer message.
static void display_footer_version(void)
{
    set_foreground_colour(palette.footer_foreground);
    set_background_colour(palette.footer_background);
    clear_screen_region(ROW_FOOTER, COL_FOOTER_MSG, ROW_FOOTER, SCREEN_WIDTH - 1);
    prints(ROW_FOOTER, 64, MT_VERSION "." GIT_HASH);
#if defined (__x86_64__)
    prints(ROW_FOOTER, 74, ".x64");
#elif defined (__i386__)
    prints(ROW_FOOTER, 74, ".x32");
#elif defined (__loongarch_lp64)
    prints(ROW_FOOTER, 74, ".la64");
#elif defined (__aarch64__)
    prints(ROW_FOOTER, 74, ".arm64");
#endif
    set_foreground_colour(palette.foreground);
    set_background_colour(palette.background);
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void display_init(void)
{
    cursor_off();

    palette = palettes[dark_mode];
    set_background_colour(palette.background);

    clear_screen();

    /* The commented horizontal lines provide visual cue for where and how
     * they will appear on the screen. They are drawn down below using
     * Extended ASCII characters.
     */

    set_foreground_colour(palette.title_foreground);
    set_background_colour(palette.title_background);
    clear_screen_region(ROW_TITLE, 0, ROW_TITLE, COL_INFO_END);
#ifdef DIMM_DIAG
    prints(ROW_TITLE, 0, " Memtest86+ v" MT_VERSION " DIAG");
    set_foreground_colour(RED);
    printc(ROW_TITLE, 10, '+');
#else
    prints(ROW_TITLE, 0, "      Memtest86+ v" MT_VERSION);
    set_foreground_colour(RED);
    printc(ROW_TITLE, 15, '+');
#endif
    set_foreground_colour(palette.foreground);
    set_background_colour(palette.background);
    prints(ROW_CPU_CLK,  0, "CLK/Temp:   N/A             | Pass   %");
    prints(ROW_L1_CACHE, 0, "L1 Cache:   N/A             | Test   %");
    prints(ROW_L2_CACHE, 0, "L2 Cache:   N/A             | Test #");
    prints(ROW_L3_CACHE, 0, "L3 Cache:   N/A             | Testing:");
    prints(ROW_MEMORY,   0, "Memory  :   N/A             | Pattern:");
//  prints(6,            0, "--------------------------------------------------------------------------------");
    prints(ROW_CPU,      0, "CPU:                      SMP: N/A        | Time:           Status: Init.");
    prints(ROW_USING,    0, "Using:                                    | Pass:           Errors:");
//  prints(9,            0, "--------------------------------------------------------------------------------");

    if (ecc_status.ecc_enabled) {
        prints(ROW_COUNTS, 57, "Err:        ECC:");
    }

    for (int i = 0; i < SCREEN_WIDTH; i++) {
        print_char(6, i, 0xc4);
        print_char(9, i, 0xc4);
    }
    for (int i = 0; i < 6; i++) {
        print_char(i, 28, 0xb3);
    }
    for (int i = 7; i < 10; i++) {
        print_char(i, 42, 0xb3);
    }

    print_char(6, 28, 0xc1);
    print_char(6, 42, 0xc2);
    print_char(9, 42, 0xc1);

    set_foreground_colour(palette.footer_foreground);
    set_background_colour(palette.footer_background);
    clear_screen_region(ROW_FOOTER, 0, ROW_FOOTER, SCREEN_WIDTH - 1);
    if (result_page_available()) {
        prints(ROW_FOOTER, 0, " <ESC> Exit <F1> Settings <F2> DIMMs <Space> Scroll lock");
        scroll_lock_col = 52;
    } else {
        prints(ROW_FOOTER, 0, " <ESC> Exit  <F1> Settings  <Space> Scroll lock");
    }
    display_footer_version();

    if (cpu_model) {
        display_cpu_model(cpu_model);
    }
#if defined(__aarch64__)
    // Generic timer does not run at CPU clock. Use the PMU instead
    if (cpu_clk_mhz) {
        display_cpu_clk((int)cpu_clk_mhz);
    }
#else
    if (clks_per_msec) {
        display_cpu_clk((int)(clks_per_msec / 1000));
    }
#endif
#if TESTWORD_WIDTH < 64
    if (cpuid_info.flags.lm) {
        display_cpu_addr_mode(" [LM]");
    } else if (cpuid_info.flags.pae) {
        display_cpu_addr_mode("[PAE]");
    }
#endif
    if (l1_cache) {
        display_l1_cache_size(l1_cache);
    }
    if (l2_cache) {
        display_l2_cache_size(l2_cache);
    }
    if (l3_cache) {
        display_l3_cache_size(l3_cache);
    }
    if (l1_cache_speed) {
        display_l1_cache_speed(l1_cache_speed);
    }
    if (l2_cache_speed) {
        display_l2_cache_speed(l2_cache_speed);
    }
    if (l3_cache_speed) {
        display_l3_cache_speed(l3_cache_speed);
    }
    if (ram_speed) {
        display_ram_speed(ram_speed);
    }
    if (num_pm_pages) {
        // Round to nearest MB.
        display_memory_size(1024 * ((num_pm_pages + 128) / 256));
    }

    scroll_message_row = ROW_SCROLL_T;
}

void display_cpu_topology(void)
{
    extern int num_enabled_cpus;
    int num_cpu_sockets = 1;

    // Display Thread Count and Thread Dispatch Mode
    if (smp_enabled) {
        display_threading(num_enabled_cpus, cpu_mode_str[cpu_mode]);
    } else {
        display_threading_disabled();
    }

    // If topology failed, assume topology according to APIC
    if (cpuid_info.topology.core_count <= 0) {

        cpuid_info.topology.core_count = num_available_cpus;
        cpuid_info.topology.thread_count = num_available_cpus;

        if(cpuid_info.flags.htt && num_available_cpus >= 2 && num_available_cpus % 2 == 0) {
            cpuid_info.topology.core_count /= 2;
        }
    }

    // Compute number of sockets according to individual CPU core count
    if (num_available_cpus > cpuid_info.topology.thread_count &&
        num_available_cpus % cpuid_info.topology.thread_count == 0) {
        num_cpu_sockets  = num_available_cpus / cpuid_info.topology.thread_count;
    }

    // Display P/E-Core count for Hybrid CPUs.
    if (cpuid_info.topology.is_hybrid) {
        if (cpuid_info.topology.pcore_count > 1) {

            if (cpuid_info.flags.htt && cpuid_info.topology.thread_per_core > 1 &&
                (cpuid_info.topology.thread_count - cpuid_info.topology.ecore_count) == cpuid_info.topology.pcore_count) {
                    cpuid_info.topology.pcore_count /= 2;
            }

            display_cpu_topo_hybrid(cpuid_info.topology.pcore_count,
                                    cpuid_info.topology.ecore_count,
                                    cpuid_info.topology.thread_count);
        } else {
            display_cpu_topo_hybrid_short(cpuid_info.topology.thread_count);
        }
        return;
    }

    // Condensed display for multi-socket motherboard
    if (num_cpu_sockets > 1) {
        display_cpu_topo_multi_socket(num_cpu_sockets,
                                      num_cpu_sockets * cpuid_info.topology.core_count,
                                      num_cpu_sockets * cpuid_info.topology.thread_count);
        return;
    }

    if (cpuid_info.topology.thread_count < 100) {
        display_cpu_topo(cpuid_info.topology.core_count,
                         cpuid_info.topology.thread_count);
    } else {
        display_cpu_topo_short(cpuid_info.topology.core_count,
                               cpuid_info.topology.thread_count);
    }

}

void post_display_init(void)
{
    const char *vendor, *product;
    get_smbios_board_info(&vendor, &product);
    if (vendor != NULL) {
        display_dmi_mb(vendor, product);
    }

    if (print_spd_startup_info() == 0) {
        // No SPD data, fall back to SMBIOS Type 17 info.
        print_dmi_memory_info();
    }

    if (imc.freq) {
        // Try to get RAM information from IMC
        display_spec_mode("IMC: ");
        if (imc.type[3] == '5') {
            display_spec_ddr5(imc.freq, imc.type, imc.tCL, imc.tCL_dec, imc.tRCD, imc.tRP, imc.tRAS);
        } else {
            display_spec_ddr(imc.freq, imc.type, imc.tCL, imc.tCL_dec, imc.tRCD, imc.tRP, imc.tRAS);
        }
        display_mode = DISPLAY_MODE_IMC;
    } else if (ram.freq > 0 && ram.tCL > 0) {
        // If not available, grab max memory specs from SPD
        display_spec_mode("RAM: ");
        if (ram.freq <= 166) {
            display_spec_sdr(ram.freq, ram.type, ram.tCL, ram.tRCD, ram.tRP, ram.tRAS);
        } else {
            display_spec_ddr(ram.freq, ram.type, ram.tCL, ram.tCL_dec, ram.tRCD, ram.tRP, ram.tRAS);
        }
        display_mode = DISPLAY_MODE_SPD;
    } else {
        // If nothing available, fallback to "Using Core" Display
        display_mode = DISPLAY_MODE_NA;
    }
}

void display_start_run(void)
{
    if (!enable_trace && !enable_sm) {
        clear_message_area();
    }

    clear_screen_region(ROW_STATUS, 49, ROW_STATUS, 57);                    // run time

    if (ecc_status.ecc_enabled) {
        clear_screen_region(ROW_COUNTS, 49, ROW_COUNTS, 53);                // pass number
        clear_screen_region(ROW_COUNTS, 61, ROW_COUNTS, 68);                // error count
        clear_screen_region(ROW_COUNTS, 74, ROW_COUNTS, SCREEN_WIDTH - 1);  // ecc error count
    } else {
        clear_screen_region(ROW_COUNTS, 49, ROW_COUNTS, 59);                // pass number
        clear_screen_region(ROW_COUNTS, 68, ROW_COUNTS, SCREEN_WIDTH - 1);  // error count
    }

    display_pass_count(0);
    error_count = 0;
    display_error_count();
    if (clks_per_msec > 0) {
        // If we've measured the CPU speed, we know the TSC is available.
        run_start_time = get_tsc();
        next_spin_time = run_start_time + SPINNER_PERIOD * clks_per_msec;
    }
    display_spinner('-');
    display_status("Testing");

    if (enable_tty){
        tty_full_redraw();
    }
}

static void draw_bar_track(int row)
{
    for (int col = COL_TEST; col < COL_TEST + BAR_LENGTH; col++) {
        printc(row, col, 0xfa);
    }
}

void display_start_pass(void)
{
    clear_screen_region(ROW_PASS, COL_TEST, ROW_PASS, SCREEN_WIDTH - 1);    // progress bar
    draw_bar_track(ROW_PASS);
    display_pass_percentage(0);
    pass_bar_length = 0;
    pass_ticks = 0;
}

void display_start_test(void)
{
    clear_screen_region(ROW_TEST, COL_TEST, ROW_TEST_NAME, SCREEN_WIDTH - 1);   // progress bar, test details
    clear_screen_region(ROW_TESTING, COL_TEST, ROW_TESTING, COL_TESTING_END);   // Avoid erasing paging/NUMA mode
    clear_screen_region(ROW_PATTERN, COL_TEST, ROW_PATTERN, SCREEN_WIDTH - 1);
    clear_screen_region(ROW_TEST_NAME, 36, ROW_TEST_NAME, 37);                  // test number
    draw_bar_track(ROW_TEST);
    display_test_percentage(0);
    display_test_number(test_num);
    display_test_description(test_list[test_num].description);
    test_bar_length = 0;
    test_ticks = 0;
}

static int progress_pct(int ticks, int total)
{
    int pct = (total > 0) ? 100 * ticks / total : 0;
    return (pct > 100) ? 100 : pct;
}

// Renders the test and pass progress from the tick counters.
static void render_progress(void)
{
    pass_type_t pass_type = (pass_num == 0) ? FAST_PASS : FULL_PASS;

    int pct = progress_pct(test_ticks, ticks_per_test[pass_type][test_num]);
    display_test_percentage(pct);
    display_test_bar((BAR_LENGTH * pct) / 100);

    pct = progress_pct(pass_ticks, ticks_per_pass[pass_type]);
    display_pass_percentage(pct);
    display_pass_bar((BAR_LENGTH * pct) / 100);
}

// NUMA context masters count concurrently.
static void count_progress_tick(void)
{
    __sync_fetch_and_add(&test_ticks, 1);
    __sync_fetch_and_add(&pass_ticks, 1);
}

void display_progress_tick(void)
{
    count_progress_tick();
    render_progress();
}

unsigned int numa_active_jobs(void)
{
    unsigned int active = 0;
    for (unsigned int c = 0; c < num_bound_execution_contexts; c++) {
        if (!__atomic_load_n(&test_contexts[c].windows_exhausted, __ATOMIC_ACQUIRE)) {
            active++;
        }
    }
    return active;
}

// NUMA Testing line: active/total jobs and the pages tested in this stage. A master finding
// ui_mutex taken skips the update.
void display_test_addresses_numa(void)
{
    unsigned int jobs = num_bound_execution_contexts;
    if (jobs == 0) {
        return;
    }
    uint64_t tested = __atomic_load_n(&test_pages_done, __ATOMIC_ACQUIRE);
    if (tested > num_pages_to_test) {
        tested = num_pages_to_test;
    }
    if (!spin_trylock(ui_mutex)) {
        return;
    }
    display_test_stage_description("%i/%i jobs [%kB/%kB]", (uintptr_t)numa_active_jobs(), (uintptr_t)jobs,
                                   tested << 2, num_pages_to_test << 2);
    spin_unlock(ui_mutex);
}

void display_error_count(void)
{
    if (ecc_status.ecc_enabled) {
        display_err_count_with_ecc(error_count, error_count_cecc);
    } else {
        display_err_count_without_ecc(error_count);
    }
}

void display_temperature(void)
{
    if (enable_temp_cpu) {
        // Display CPU Temperature
        int actual_cpu_temp = get_cpu_temp();

        if (actual_cpu_temp == TEMP_INVALID) {
            if (max_cpu_temp == TEMP_INVALID) {
                enable_temp_cpu = false;
            }
            return;
        }

        if (max_cpu_temp == TEMP_INVALID || max_cpu_temp < actual_cpu_temp) {
            max_cpu_temp = actual_cpu_temp;
        }

        display_cpu_temperature(actual_cpu_temp, max_cpu_temp);
    }

    if (enable_temp_ram) {
        // Display RAM Temperature (DDR5+ Only) - LA64 unsupported yet
        if (dmi_memory_device_type == DMI_DDR5 && !strstr(cpuid_info.vendor_id.str, "Loongson")) {

            for (int i = 0; i < MAX_SPD_SLOT; i++) {

                if (!ram_slot_info[i].isPopulated || !ram_slot_info[i].hasTempSensor)
                    continue;

                int ram_temp = get_ram_temp(i);

                if (ram_temp != TEMP_INVALID) {
                    display_ram_temperature(ram_temp, ram_slot_info[i].display_idx)
                }
            }
        }
    }
}

void display_big_status(bool pass)
{
    if (!enable_big_status || big_status_displayed || result_page_shown()) {
        return;
    }

    save_screen_region(POP_STATUS_REGION, popup_status_save_buffer);

    set_background_colour(palette.popup_background);
    set_foreground_colour(pass ? GREEN : RED);
    clear_screen_region(POP_STATUS_REGION);

    if (pass) {
        prints(POP_STAT_R+1, POP_STAT_C+5, "######      ##      #####    #####  ");
        prints(POP_STAT_R+2, POP_STAT_C+5, "##   ##    ####    ##   ##  ##   ## ");
        prints(POP_STAT_R+3, POP_STAT_C+5, "##   ##   ##  ##   ##       ##      ");
        prints(POP_STAT_R+4, POP_STAT_C+5, "######   ##    ##   #####    #####  ");
        prints(POP_STAT_R+5, POP_STAT_C+5, "##       ########       ##       ## ");
        prints(POP_STAT_R+6, POP_STAT_C+5, "##       ##    ##  ##   ##  ##   ## ");
        prints(POP_STAT_R+7, POP_STAT_C+5, "##       ##    ##   #####    #####  ");
    } else {
        prints(POP_STAT_R+1, POP_STAT_C+5, "#######     ##      ######   ##     ");
        prints(POP_STAT_R+2, POP_STAT_C+5, "##         ####       ##     ##     ");
        prints(POP_STAT_R+3, POP_STAT_C+5, "##        ##  ##      ##     ##     ");
        prints(POP_STAT_R+4, POP_STAT_C+5, "#####    ##    ##     ##     ##     ");
        prints(POP_STAT_R+5, POP_STAT_C+5, "##       ########     ##     ##     ");
        prints(POP_STAT_R+6, POP_STAT_C+5, "##       ##    ##     ##     ##     ");
        prints(POP_STAT_R+7, POP_STAT_C+5, "##       ##    ##   ######   ###### ");
    }

    prints(POP_STAT_R+8, POP_STAT_C+5, "                                    ");
    prints(POP_STAT_R+9, POP_STAT_C+5, "Press any key to remove this banner ");

    set_foreground_colour(palette.foreground);
    set_background_colour(palette.background);
    big_status_displayed = true;
}

void restore_big_status(void)
{
    if (!big_status_displayed) {
        return;
    }

    // An end-of-pass result page stands in for the banner.
    if (result_page_shown()) {
        result_page_hide();
    } else {
        restore_screen_region(POP_STATUS_REGION, popup_status_save_buffer);
    }
    big_status_displayed = false;
}

void display_pass_result(bool pass)
{
    if (!enable_big_status) {
        return;
    }
    // Redrawn here, while no test is running, rather than by the next timed update.
    if (result_page_shown()) {
        result_page_refresh();
        return;
    }
    restore_big_status();
    // Not after the first (reduced) pass, and on desktop DIMMs only.
    if (pass_num >= 2 && result_page_auto() && result_page_show()) {
        big_status_displayed = true;
    } else {
        display_big_status(pass);
    }
}

#ifdef DIMM_DIAG
// F3 shows the DIMM decoder diagnostics pages.
static uint16_t diag_save_buffer[SCREEN_WIDTH * SCREEN_HEIGHT];

static void diag_show(void)
{
    static const char * const title[] = { "status and slots", "registers", "errors" };

    save_screen_region(0, 0, SCREEN_HEIGHT - 1, SCREEN_WIDTH - 1, diag_save_buffer);
    set_background_colour(BLACK);
    set_foreground_colour(WHITE);
    for (int page = 1; page <= 3; page++) {
        clear_screen_region(0, 0, SCREEN_HEIGHT - 1, SCREEN_WIDTH - 1);
        printf(0, 0, "DIMM decode diagnostics %i/3: %s", page, title[page - 1]);
        prints(SCREEN_HEIGHT - 1, 0, "Any key: next page");
        if (page == 3) {
            dimm_err_diag_page();
        } else {
            memctrl_diag_page(page);
        }
        if (enable_tty) {
            tty_send_region(0, 0, SCREEN_HEIGHT - 1, SCREEN_WIDTH - 1);
        }
        while (get_key() == '\0') {
            usleep(1000);
        }
    }
    restore_screen_region(0, 0, SCREEN_HEIGHT - 1, SCREEN_WIDTH - 1, diag_save_buffer);
    set_background_colour(palette.background);
    set_foreground_colour(palette.foreground);
    if (enable_tty) {
        tty_send_region(0, 0, SCREEN_HEIGHT - 1, SCREEN_WIDTH - 1);
    }
}
#endif

// F12: classic -> dark -> screen off -> classic.
static void next_theme(void)
{
    // Blanked first: the shadow buffer is back to classic before the screen is shown again.
    if (dark_mode) {
        screen_blank();
        screen_off = true;
    }
    dark_mode = !dark_mode;

    screen_palette_t old = palette;
    palette = palettes[dark_mode];
    for (int row = 0; row < SCREEN_HEIGHT; row++) {
        for (int col = 0; col < SCREEN_WIDTH; col++) {
            vga_char_t cell = shadow_buffer[row][col];
            uint8_t fg = cell.attr & 0x0f;
            uint8_t bg = cell.attr >> 4;
            if (bg == old.background) {
                bg = palette.background;
            }
            if (row == ROW_FOOTER && fg == old.footer_foreground) {
                fg = palette.footer_foreground;
            }
            cell.attr = bg << 4 | fg;
            restore_screen_region(row, col, row, col, &cell.value);
        }
    }
    set_background_colour(palette.background);
}

static void handle_input(void)
{
    char input_key = get_key();

    if (input_key == '\0') {
        return;
    } else if (screen_off) {
        screen_off = false;
        screen_release();
        return;
    } else if (big_status_displayed) {
        restore_big_status();
        // A banner shown before the first automatic page doesn't cancel it.
        enable_big_status = pass_num < 2 && result_page_auto();
        return;
    } else if (result_page_shown()) {
        result_page_hide();
        return;
    }

    switch (input_key) {
      case ESC:
        clear_message_area();
        display_notice("Rebooting...");
        reboot();
        break;
      case '1':
        config_menu(false);
        break;
      case '2':
        result_page_show();
        break;
#ifdef DIMM_DIAG
      case '3':
        diag_show();
        break;
#endif
      case F12:
        next_theme();
        break;
      case ' ':
        toggle_scroll_lock();
        break;
      case '\n':
        scroll_wait = false;
        break;
      default:
        break;
    }
}

void check_input(void)
{
    // The menu and USB save paths overflow an AP stack slot.
    call_on_ui_stack(handle_input);
}

void set_scroll_lock(bool enabled)
{
    scroll_lock = enabled;
    set_foreground_colour(palette.footer_foreground);
    prints(ROW_FOOTER, scroll_lock_col, scroll_lock ? "unlock" : "lock  ");
    set_foreground_colour(palette.foreground);
}

void toggle_scroll_lock(void)
{
    set_scroll_lock(!scroll_lock);
}

void scroll(void)
{
    if (scroll_message_row < ROW_SCROLL_B) {
        scroll_message_row++;
    } else {
        // Only the master CPU may poll the keyboard, so the scroll-lock
        // single-step wait is only available to it (to context 0's master in NUMA).
        if (test_is_primary_context_master(smp_my_cpu_num())) {
            // The message takes the place of the version while waiting.
            bool single_step = scroll_lock;
            if (single_step) {
                display_footer_message("<Enter> Single step   ");
            }
            scroll_wait = true;
            do {
                check_input();
            } while (scroll_wait && scroll_lock);

            scroll_wait = false;
            if (single_step) {
                display_footer_version();
            }
        }
        scroll_screen_region(ROW_SCROLL_T, 0, ROW_SCROLL_B, SCREEN_WIDTH - 1);
    }
}

// Advances the timing state; true when the once-per-second updates are due. Lock-free, so the
// canary and ECC checks run even when the UI try-lock fails.
static bool tick_new_second(int *act_sec)
{
    if (clks_per_msec > 0) {
        uint64_t current_time = get_tsc();
        int secs = (current_time - run_start_time) / (1000 * (uint64_t)clks_per_msec);
        *act_sec = secs;   // full elapsed seconds: minutes/hours derive from it
    }
    if (*act_sec != prev_sec) {
        prev_sec = *act_sec;
        timed_update_done = false;
    }
    return !timed_update_done;
}

// Run-time and spinner updates; caller holds ui_mutex.
static void ui_spinner_and_runtime(int act_sec)
{
    if (clks_per_msec > 0) {
        int mins = act_sec / 60;
        int hours = mins / 60; mins %= 60;
        display_run_time(hours, mins, act_sec % 60);
    }

    bool update_spinner = true;
    if (clks_per_msec > 0) {
        uint64_t current_time = get_tsc();
        if (current_time >= next_spin_time) {
            next_spin_time = current_time + SPINNER_PERIOD * clks_per_msec;
        } else {
            update_spinner = false;
        }
    }
    if (update_spinner) {
        spin_idx = (spin_idx + 1) % NUM_SPIN_STATES;
        display_spinner(spin_state[spin_idx]);
    }
}

// Temperature and TTY updates; caller holds ui_mutex.
static void ui_temperature_and_tty(int act_sec)
{
    display_temperature();
    if (enable_tty && act_sec % tty_update_period == 0) {
        tty_partial_redraw();
    }
}

// The FAIL banner; caller holds ui_mutex.
static void ui_error_banner(void)
{
    // Display FAIL banner if (new) errors detected
    if (err_banner_redraw && !big_status_displayed && error_count > 1) {
        display_big_status(false);
    }
    result_page_refresh();
}

// Canary and ECC checks: they may take error_mutex (order error -> ui), so not under ui_mutex.
static void ui_errors_and_hw(void)
{
    // A corrupted stack canary means a CPU overran its stack slot and may
    // have corrupted the thread-local barrier flags below it (see boot.h).
    static int last_overflow_cpu = -1;
    int overflow_cpu = stack_canary_check();
    if (overflow_cpu >= 0 && overflow_cpu != last_overflow_cpu) {
        last_overflow_cpu = overflow_cpu;
        do_trace(overflow_cpu, "CPU stack overflow detected - test results are unreliable");
    }

    // Check ECC Errors
    memctrl_poll_ecc();

    timed_update_done = true;
}

// The run time, spinner and once-per-second updates: the master, the NUMA UI owner, the bit-fade delay.
void update_timed_ui(void)
{
    int act_sec = 0;
    bool once_per_second = tick_new_second(&act_sec);
    // Try-lock, and the error helpers (which may take error_mutex) outside the UI lock.
    if (spin_trylock(ui_mutex)) {
        ui_spinner_and_runtime(act_sec);
        if (once_per_second) {
            ui_temperature_and_tty(act_sec);
            ui_error_banner();
        }
        spin_unlock(ui_mutex);
    }
    if (once_per_second) {
        ui_errors_and_hw();
    }
}

// True when this context owns the once-per-second UI. When the owner's team is done, a
// still-running context takes over, so the UI stays alive during the tail.
static bool ui_owner_is(int context)
{
    int owner = __atomic_load_n(&ui_owner_context, __ATOMIC_ACQUIRE);
    if (owner == context) {
        return true;
    }
    if (!__atomic_load_n(&test_contexts[owner].windows_exhausted, __ATOMIC_ACQUIRE)) {
        return false;
    }
    int expected = owner;
    return __atomic_compare_exchange_n(&ui_owner_context, &expected, context,
                                       false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

// NUMA tick: the context master counts the team's tick and renders progress (try-lock, never
// waiting for another master). The UI owner also services input and the once-per-second updates.
static void do_tick_numa(int my_cpu)
{
    test_context_t *ctx = test_context();
    int context = test_context_index();

    if (my_cpu == ctx->master_cpu_num) {
        // One tick per team: they add up to the dummy run's calibration.
        count_progress_tick();

        // The UI owner polls the keyboard and may enter the blocking menu. Both
        // locks keep the other teams' errors and drawing off the popup meanwhile.
        if (ui_owner_is(context)) {
            spin_lock(error_mutex);
            spin_lock(ui_mutex);
            check_input();
            spin_unlock(ui_mutex);
            spin_unlock(error_mutex);
            if (bail) {
                // Propagate the stop request to every team.
                test_publish_cancel_request();
            }
        }

        if (spin_trylock(ui_mutex)) {
            render_progress();
            spin_unlock(ui_mutex);
        }

        if (ui_owner_is(context)) {
            update_timed_ui();
            error_update();
        }

        if (__atomic_load_n(&global_cancel_requested, __ATOMIC_ACQUIRE)) {
            test_request_cancel(context);
        }
    }

    if (power_save < POWER_SAVE_HIGH) {
        barrier_spin_wait(test_run_barrier());
    } else {
        barrier_halt_wait(test_run_barrier());
    }
}

// Handles the once-per-tick progress display (do_tick_numa() in NUMA).
void do_tick(int my_cpu)
{
    if (numa_run_active) {
        do_tick_numa(my_cpu);
        return;
    }

    bool use_spin_wait = (power_save < POWER_SAVE_HIGH);
    if (use_spin_wait) {
        barrier_spin_wait(run_barrier);
    } else {
        barrier_halt_wait(run_barrier);
    }

    if (master_cpu == my_cpu) {
        check_input();
        error_update();
    }
    if (use_spin_wait) {
        barrier_spin_wait(run_barrier);
    } else {
        barrier_halt_wait(run_barrier);
    }

    // Only the master CPU does the update.
    if (master_cpu != my_cpu) {
        return;
    }

    display_progress_tick();
    update_timed_ui();
}

VARARGS_NO_FP
void do_trace(int my_cpu, const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    // The trace writes the screen: lock order error_mutex, then ui_mutex.
    spin_lock(error_mutex);
    spin_lock(ui_mutex);
    scroll();
    printi(scroll_message_row, 0, my_cpu, 2, false, false);
    vprintf(scroll_message_row, 4, fmt, args);
    spin_unlock(ui_mutex);
    spin_unlock(error_mutex);
    va_end(args);
}
