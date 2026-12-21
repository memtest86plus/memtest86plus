// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2020-2022 Martin Whitaker.
// Copyright (C) 2004-2022 Sam Demeulemeester.
//
// Derived from memtest86+ config.c:
//
// ----------------------------------------------------
// config.c - MemTest-86  Version 3.4
//
// Released under version 2 of the Gnu Public License.
// By Chris Brady

#include <stdbool.h>
#include <stdint.h>

#include "boot.h"
#include "bootparams.h"

#include "cpuinfo.h"
#include "cpuid.h"
#include "hwctrl.h"
#include "keyboard.h"
#include "memsize.h"
#include "pmem.h"
#include "serial.h"
#include "screen.h"
#include "smp.h"
#include "usbhcd.h"
#include "vmem.h"

#include "read.h"
#include "print.h"
#include "string.h"
#include "unistd.h"

#include "display.h"
#include "reports.h"
#include "splash.h"
#include "test.h"

#include "tests.h"

#include "config.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define SEL_W       32
#define SEL_H       2

#define SEL_AREA    (SEL_W * SEL_H)

#define START_DELAY 5

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static uint16_t popup_save_buffer[POP_W * POP_H];
static uint16_t footer_save_buffer[COL_FOOTER_MSG];

static bool     smt_siblings_present = false;

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

uintptr_t       pm_limit_lower = 0;
uintptr_t       pm_limit_upper = 0;

uintptr_t       num_pages_to_test = 0;

cpu_mode_t      cpu_mode = PAR;

error_mode_t    error_mode = ERROR_MODE_NONE;

cpu_state_t     cpu_state[MAX_CPUS];

core_type_t     hybrid_core_type[MAX_CPUS];
bool            exclude_ecores     = true;
bool            exclude_smtcores   = true;

bool            smp_enabled        = true;

bool            enable_big_status  = true;
bool            enable_trace       = false;

bool            enable_temp_cpu    = true;
bool            enable_temp_ram    = true;              // DDR5+ temperature polling

bool            enable_sm          = true;
bool            enable_spd_crc     = true;
bool            enable_bench       = true;
bool            enable_mch_read    = true;
bool            enable_numa        = true;
bool            enable_dimm_decode = true;

bool            enable_ecc_polling = false;

bool            pause_at_start     = true;
bool            dark_mode          = false;

power_save_t    power_save         = POWER_SAVE_HIGH;

bool            enable_tty         = false;
bool            enable_tty_log     = false;             // Machine-parseable serial log instead of interactive console
int             log_max_passes     = 0;                 // Reboot after N passes in log mode (0 = unlimited)
uintptr_t       tty_address        = 0x3F8;             // Legacy IO or MMIO Address accepted
int             tty_baud_rate      = 115200;
int             tty_update_period  = 2;                 // Update TTY every 2 seconds (default)
bool            tty_new_line       = false;

uint32_t        tty_mmio_ref_clk   = UART_REF_CLK_MMIO; // Reference clock for MMIO (in Hz)
int             tty_mmio_stride    = 4;                 // Stride for MMIO (register width in bytes)
bool            tty_pl011          = false;             // UART is an ARM PL011 rather than a 16550

bool            err_banner_redraw  = false;             // Redraw banner on new errors

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static void parse_serial_params(const char *params)
{
    enable_tty = true;

    // No parameters passed (only "console"), use default
     if (params == NULL) {
        return;
    }

    // Check for an ARM PL011 UART ("console=ttyAMA,0x9000000")
    if (strncmp(params, "ttyAMA,0x", 9) == 0) {
        uintptr_t pl011_adr = hexstr2int(params+9);
        if (pl011_adr > 0xFFFF) {
            tty_pl011   = true;
            tty_address = pl011_adr;
        } else {
            enable_tty = false;
        }
        return;
    }

    // Check if console is MMIO and grab address and stride
    uintptr_t mmio_adr = 0;
    if (strncmp(params, "mmio,0x", 7) == 0) {
        mmio_adr = hexstr2int(params+7);
        tty_mmio_stride = 1;
    } else if (strncmp(params, "mmio16,0x", 9) == 0) {
        mmio_adr = hexstr2int(params+9);
        tty_mmio_stride = 2;
    } else if (strncmp(params, "mmio32,0x", 9) == 0) {
        mmio_adr = hexstr2int(params+9);
        tty_mmio_stride = 4;
    }

    if(strncmp(params, "mmio", 4) == 0) {
        if (mmio_adr > 0xFFFF) {
            tty_address = mmio_adr;
        } else {
            enable_tty = false;
        }
        return;
    }

    // No TTY port passed, use default ttyS0
    if (strncmp(params, "ttyS", 5) == 0) {
        return;
    }

    // Configure TTY port or use default
    if (params[4] >= '0' && params[4] <= '3') {
        tty_address = serial_io_ports[params[4] - '0'];
    } else {
        return;
    }

    // No Baud Rate specified, use default
    if (params[5] != ',' || params[6] == '\0') {
        return;
    }

    switch (params[6])
    {
        default:
            return;
        case '1':
            tty_baud_rate   = (params[7] == '9') ? 19200 : 115200;
            tty_update_period = (params[7] == '9') ? 4 : 2;
            break;
        case '2':
            tty_baud_rate   = 230400;
            tty_update_period = 2;
            break;
        case '3':
            tty_baud_rate   = 38400;
            tty_update_period = 4;
            break;
        case '5':
            tty_baud_rate   = 57600;
            tty_update_period = 3;
            break;
        case '7':
            tty_baud_rate   = 76800;
            tty_update_period = 3;
            break;
        case '9':
            tty_baud_rate   = 9600;
            tty_update_period = 5;
            break;
    }

}

static int parse_decimal(const char *str, const char **endptr)
{
    int value = 0;
    const char *p = str;

    // Skip leading whitespace
    while (*p == ' ' || *p == '\t') {
        p++;
    }

    // Parse digits
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        p++;
    }

    if (endptr) {
        *endptr = p;
    }

    return value;
}

static void parse_test_list(const char *params)
{
    // Disable all tests
    for (int i = 0; i < NUM_TEST_PATTERNS; i++) {
        test_list[i].enabled = false;
    }

    // No params, do not activate any tests
    if (params == NULL) {
        return;
    }

    // Parse comma-separated list of test numbers
    const char *p = params;
    while (*p != '\0') {
        // Skip whitespace and commas
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }

        // Null line termination
        if (*p == '\0') {
            break;
        }

        // Parse and validate the test number
        const char *end;
        int parse_test_num = parse_decimal(p, &end);
        if (parse_test_num < 0 || parse_test_num >= NUM_TEST_PATTERNS) {
            return;
        }

        // Enable the test
        test_list[parse_test_num].enabled = true;

        // Move to next token
        p = end;

        // Skip to comma or end
        while (*p != '\0' && *p != ',') {
            if (*p != ' ' && *p != '\t') {
                return;
            }
            p++;
        }
    }
}

static void parse_option(const char *option, const char *params)
{
    if (option[0] == '\0') return;

    // Options may be given without parameters.
    if (params == NULL) params = "";

    if (strncmp(option, "console", 8) == 0) {
        parse_serial_params(params);
    } else if (strncmp(option, "log", 4) == 0) {
        parse_serial_params(params);
        enable_tty_log = enable_tty;
    } else if (strncmp(option, "maxpasses", 10) == 0) {
        log_max_passes = parse_decimal(params, &params);
    } else if (strncmp(option, "newline", 7) == 0) {
        tty_new_line = true;
    } else if (strncmp(option, "cpuseqmode", 11) == 0) {
        if (strncmp(params, "par", 4) == 0) {
            cpu_mode = PAR;
        } else if (strncmp(params, "seq", 4) == 0) {
            cpu_mode = SEQ;
        } else if (strncmp(params, "rr", 3) == 0 || strncmp(params, "one", 4) == 0) {
            cpu_mode = ONE;
        }
    } else if (strncmp(option, "ecc", 4) == 0) {
        enable_ecc_polling = true;
    } else if (strncmp(option, "dark", 5) == 0) {
        dark_mode = true;
    } else if (strncmp(option, "reportmode", 11) == 0) {
        if (strncmp(params, "none", 5) == 0) {
            error_mode = ERROR_MODE_NONE;
        } else if (strncmp(params, "summary", 8) == 0) {
            error_mode = ERROR_MODE_SUMMARY;
        } else if (strncmp(params, "address", 8) == 0) {
            error_mode = ERROR_MODE_ADDRESS;
        } else if (strncmp(params, "badram", 7) == 0) {
            error_mode = ERROR_MODE_BADRAM;
        } else if (strncmp(params, "memmap", 7) == 0) {
            error_mode = ERROR_MODE_MEMMAP;
        } else if (strncmp(params, "pages", 6) == 0) {
            error_mode = ERROR_MODE_PAGES;
        }
    } else if (strncmp(option, "keyboard", 9) == 0 && params != NULL) {
        if (strncmp(params, "legacy", 7) == 0) {
            keyboard_types = KT_LEGACY;
        } else if (strncmp(params, "usb", 4) == 0) {
            keyboard_types = KT_USB;
        } else if (strncmp(params, "both", 5) == 0) {
            keyboard_types = KT_USB|KT_LEGACY;
        }
    } else if (strncmp(option, "nobench", 8) == 0) {
        enable_bench = false;
    } else if (strncmp(option, "nobigstatus", 12) == 0) {
        enable_big_status = false;
    } else if (strncmp(option, "nodimmdecode", 13) == 0) {
        enable_dimm_decode = false;
    } else if (strncmp(option, "noehci", 7) == 0) {
        usb_init_options |= USB_IGNORE_EHCI;
    } else if (strncmp(option, "nomch", 6) == 0) {
        enable_mch_read = false;
    } else if (strncmp(option, "nopause", 8) == 0) {
        pause_at_start = false;
    } else if (strncmp(option, "nosm", 5) == 0) {
        enable_sm = false;
    } else if (strncmp(option, "nosmp", 6) == 0) {
        smp_enabled = false;
    } else if (strncmp(option, "smt", 4) == 0) {
        exclude_smtcores = false;
    } else if (strncmp(option, "nospdcrc", 9) == 0) {
        enable_spd_crc = false;
    } else if (strncmp(option, "numa", 5) == 0) {
        // "on" and "par" are kept as aliases; an unknown mode (e.g. a typo) turns NUMA off.
        enable_numa = params[0] == '\0' || strncmp(params, "on", 3) == 0 || strncmp(params, "par", 4) == 0;
    } else if (strncmp(option, "nonuma", 7) == 0) {
        enable_numa = false;
    } else if (strncmp(option, "powersave", 10) == 0) {
        if (strncmp(params, "off", 4) == 0) {
            power_save = POWER_SAVE_OFF;
        } else if (strncmp(params, "low", 4) == 0) {
            power_save = POWER_SAVE_LOW;
        } else if (strncmp(params, "high", 5) == 0) {
            power_save = POWER_SAVE_HIGH;
        }
    } else if (strncmp(option, "trace", 6) == 0) {
        enable_trace = true;
    } else if (strncmp(option, "usbdebug", 9) == 0) {
        usb_init_options |= USB_DEBUG;
        if (strncmp(params, "hub", 4) == 0) {
            usb_init_options |= USB_DEBUG_HUB;
        } else if (strncmp(params, "kbd", 4) == 0) {
            usb_init_options |= USB_DEBUG_KBD;
	}
    } else if (strncmp(option, "usbinit", 8) == 0) {
        if (strncmp(params, "1", 2) == 0) {
            usb_init_options |= USB_2_STEP_INIT;
        } else if (strncmp(params, "2", 2) == 0) {
            usb_init_options |= USB_EXTRA_RESET;
        } else if (strncmp(params, "3", 2) == 0) {
            usb_init_options |= USB_2_STEP_INIT|USB_EXTRA_RESET;
        }
    } else if (strncmp(option, "testlist", 9) == 0) {
        parse_test_list(params);
    }
}

static void parse_command_line(char *cmd_line, int cmd_line_size)
{
    const char *option = cmd_line;
    const char *params = NULL;
    for (int i = 0; i < cmd_line_size; i++) {
        switch (cmd_line[i]) {
          case '\0':
            parse_option(option, params);
            return;
          case ' ':
            cmd_line[i] = '\0';
            parse_option(option, params);
            option = &cmd_line[i+1];
            params = NULL;
            break;
          case '=':
            cmd_line[i] = '\0';
            params = &cmd_line[i+1];
            break;
          default:
            break;
        }
    }
}

static void display_initial_notice(void)
{
    const char *notice = smp_enabled
        ? "Press <F1> to configure, <F2> to disable SMP, <Enter> to start testing"
        : "Press <F1> to configure, <F2> to enable SMP, <Enter> to start testing ";
    display_notice(notice);
    splash_notice(notice);
}

static void update_num_pages_to_test(void)
{
    num_pages_to_test = 0;
    for (int i = 0; i < pm_map_size; i++) {
        if (pm_map[i].start >= pm_limit_lower && pm_map[i].end <= pm_limit_upper) {
            num_pages_to_test += pm_map[i].end - pm_map[i].start;
            continue;
        }
        if (pm_map[i].start < pm_limit_lower) {
            if (pm_map[i].end < pm_limit_lower) {
                continue;
            }
            if (pm_map[i].end > pm_limit_upper) {
                num_pages_to_test += pm_limit_upper - pm_limit_lower;
            } else {
                num_pages_to_test += pm_map[i].end - pm_limit_lower;
            }
            continue;
        }
        if (pm_map[i].end > pm_limit_upper) {
            if (pm_map[i].start > pm_limit_upper) {
                continue;
            }
            num_pages_to_test += pm_limit_upper - pm_map[i].start;
        }
    }
}

static void clear_popup_row(int row)
{
    clear_screen_region(row, POP_C, row, POP_LAST_C);
}

static void display_input_message(int row, const char *message)
{
    clear_popup_row(row);
    prints(row, POP_LM, message);
    if (enable_tty) tty_send_region(POP_REGION);
}

static void display_error_message(int row, const char *message)
{
    clear_popup_row(row);
    set_foreground_colour(YELLOW);
    prints(row, POP_LM, message);
    set_foreground_colour(palette.popup_foreground);
    if (enable_tty) tty_send_region(POP_REGION);
}

static void set_row_colours(int row, uint8_t attr)
{
    for (int col = POP_C + 1; col < POP_LAST_C; col++) {
        vga_char_t cell = shadow_buffer[row][col];
        cell.attr = attr;
        restore_screen_region(row, col, row, col, &cell.value);
    }
}

// Waits for a key in a menu with its entries on rows POP_R+3 to last_row.
// Up / down move the highlighted entry, Enter returns its function key.
static char menu_key(int *row, int last_row)
{
    uint8_t normal = palette.popup_background << 4 | palette.popup_foreground;
    uint8_t bar    = palette.popup_foreground << 4 | palette.popup_background;

    while (true) {
        set_row_colours(*row, bar);
        if (enable_tty) {
            tty_send_region(POP_REGION);
        }
        char ch;
        while ((ch = get_key()) == '\0') {
            usleep(1000);
        }
        if (ch == '\n') {
            return (*row == last_row) ? '0' : '1' + (*row - (POP_R+3));
        }
        if (ch != 'u' && ch != 'd') {
            return ch;
        }
        set_row_colours(*row, normal);
        // Blank and greyed lines are skipped.
        do {
            *row += (ch == 'd') ? 1 : -1;
            if (*row > last_row) {
                *row = POP_R+3;
            } else if (*row < POP_R+3) {
                *row = last_row;
            }
        } while (shadow_buffer[*row][POP_LI].value != (normal << 8 | '<'));
    }
}

static void display_selection_header(int row, int max_num, int offset)
{
    int i;

    prints(row, POP_LM, "Current selection:");
    if (max_num >= SEL_AREA) {
        prints(row, POP_LM+18, "  (scroll L R)");
        printc(row, POP_LM+28, 0x1b);
        printc(row, POP_LM+30, 0x1a);
    }
    row++;
    printi(row, POP_LM-2, offset, 3, false, false);
    offset++;
    for (i = 1; i < SEL_W && offset < max_num; i++) {
        printc(row, POP_LM+i, i%8 || (max_num < 16) ? 0xc4 : 0xc2);
        offset++;
    }
    if (i == SEL_W) {
        int data_rows = (max_num + SEL_W) / SEL_W;
        if (data_rows > SEL_H) {
            data_rows = SEL_H;
        }
        row += data_rows + 1;
        offset += SEL_W * (data_rows - 2);
        for (i = 0; i < (SEL_W - 1) && offset < max_num; i++) {
            printc(row, POP_LM+i, i==0 ? 0xc0 : i%8 ? 0xc4 : 0xc1);
            offset++;
        }
    }
    printi(row, POP_LM+i, offset, 3, false, true);
}

static void display_enabled(int row, int n, bool enabled)
{
    if (n >= 0 && n < SEL_AREA) {
        printc(row + (n / SEL_W), POP_LM + (n % SEL_W), enabled ? '*' : '.');
    }
}

static bool set_all_tests(bool enabled)
{
    clear_popup_row(POP_R+14);
    for (int i = 0; i < NUM_TEST_PATTERNS; i++) {
        test_list[i].enabled = enabled;
        display_enabled(POP_R+12, i, enabled);
    }
    return true;
}

static bool add_or_remove_test(bool add)
{

    display_input_message(POP_R+14, "Enter test #");
    int n = read_value(POP_R+14, POP_LM+12, 2, 0);
    if (n < 0 || n >= NUM_TEST_PATTERNS) {
        display_error_message(POP_R+14, "Invalid test number");
        return false;
    }
    test_list[n].enabled = add;
    display_enabled(POP_R+12, n, add);
    clear_popup_row(POP_R+14);
    return true;
}

static bool add_test_range()
{
    display_input_message(POP_R+14, "Enter first test #");
    int n1 = read_value(POP_R+14, POP_LM+18, 2, 0);
    if (n1 < 0 || n1 >= NUM_TEST_PATTERNS) {
        display_error_message(POP_R+14, "Invalid test number");
        return false;
    }
    display_input_message(POP_R+14, "Enter last test #");
    int n2 = read_value(POP_R+14, POP_LM+17, 2, 0);
    if (n2 < n1 || n2 >= NUM_TEST_PATTERNS) {
        display_error_message(POP_R+14, "Invalid test range");
        return false;
    }
    for (int i = n1; i <= n2; i++) {
        test_list[i].enabled = true;
        display_enabled(POP_R+12, i, true);
    }
    clear_popup_row(POP_R+14);
    return true;
}

static void test_selection_menu(void)
{
    clear_screen_region(POP_REGION);
    prints(POP_R+1, POP_LM, "\xfe Test Selection \xfe");
    prints(POP_R+3, POP_LI, "<F1>  Clear selection");
    prints(POP_R+4, POP_LI, "<F2>  Remove one test");
    prints(POP_R+5, POP_LI, "<F3>  Add one test");
    prints(POP_R+6, POP_LI, "<F4>  Add test range");
    prints(POP_R+7, POP_LI, "<F5>  Add all tests");
    prints(POP_R+8, POP_LI, "<F10> Exit menu");

    display_selection_header(POP_R+10, NUM_TEST_PATTERNS - 1, 0);
    for (int i = 0; i < NUM_TEST_PATTERNS; i++) {
        display_enabled(POP_R+12, i, test_list[i].enabled);
    }

    int sel = POP_R+3;
    bool exit_menu = false;
    while (!exit_menu) {
        bool changed = false;

        switch (menu_key(&sel, POP_R+8)) {
          case '1':
            changed = set_all_tests(false);
            break;
          case '2':
            changed = add_or_remove_test(false);
            break;
          case '3':
            changed = add_or_remove_test(true);
            break;
          case '4':
            changed = add_test_range();
            break;
          case '5':
            changed = set_all_tests(true);
            break;
          case '0': {
            clear_popup_row(POP_R+14);
            int num_selected = 0;
            for (int i = 0; i < NUM_TEST_PATTERNS; i++) {
                if (test_list[i].enabled) {
                    num_selected++;
                }
            }
            if (num_selected > 0) {
                exit_menu = true;
            } else {
                display_error_message(POP_R+14, "You must select at least one test");
            }
          } break;
          default:
            break;
        }
        if (changed) {
            restart = true;
            changed = false;
        }
    }

    clear_screen_region(POP_REGION);
}

static void address_range_menu(void)
{
    clear_screen_region(POP_REGION);
    prints(POP_R+1, POP_LM, "\xfe Address Range \xfe");
    prints(POP_R+3, POP_LI, "<F1>  Set lower limit");
    prints(POP_R+4, POP_LI, "<F2>  Set upper limit");
    prints(POP_R+5, POP_LI, "<F3>  Test all memory");
    prints(POP_R+6, POP_LI, "<F10> Exit menu");
    printf(POP_R+8, POP_LM, "Current range: %kB - %kB", pm_limit_lower << 2, pm_limit_upper << 2);

    int sel = POP_R+3;
    bool exit_menu = false;
    while (!exit_menu) {
        bool changed = false;

        switch (menu_key(&sel, POP_R+6)) {
          case '1': {
            display_input_message(POP_R+10, "Enter lower limit: ");
            uintptr_t page = read_value(POP_R+10, POP_LM+19, 15, -PAGE_SHIFT);
            if (page < pm_limit_upper) {
                clear_popup_row(POP_R+10);
                pm_limit_lower = page;
                changed = true;
            } else {
                display_error_message(POP_R+10, "Lower must be less than upper");
            }
          } break;
          case '2': {
            display_input_message(POP_R+10, "Enter upper limit: ");
            uintptr_t page = read_value(POP_R+10, POP_LM+19, 15, -PAGE_SHIFT);
            if (page > pm_limit_lower) {
                clear_popup_row(POP_R+10);
                pm_limit_upper = page;
                changed = true;
            } else {
                display_error_message(POP_R+10, "Upper must be greater than lower");
            }
          } break;
          case '3':
            clear_popup_row(POP_R+10);
            pm_limit_lower = 0;
            pm_limit_upper = pm_map[pm_map_size - 1].end;
            changed = true;
            break;
          case '0':
            exit_menu = true;
            break;
          default:
            break;
        }
        if (changed) {
            clear_popup_row(POP_R+8);
            printf(POP_R+8, POP_LM, "Current range: %kB - %kB", pm_limit_lower << 2, pm_limit_upper << 2);
            update_num_pages_to_test();
            restart = true;
            changed = false;
        }
    }

    clear_screen_region(POP_REGION);
}

static void set_cpu_mode(cpu_mode_t mode)
{
    printc(POP_R+3+cpu_mode, POP_LM, ' ');
    cpu_mode = mode;
    printc(POP_R+3+cpu_mode, POP_LM, '*');
}

static void cpu_mode_menu(void)
{
    clear_screen_region(POP_REGION);
    prints(POP_R+1, POP_LM, "\xfe CPU Sequencing Mode \xfe");
    prints(POP_R+3, POP_LI, "<F1>  Parallel    (PAR)");
    prints(POP_R+4, POP_LI, "<F2>  Sequential  (SEQ)");
    prints(POP_R+5, POP_LI, "<F3>  Round robin (RR)");
    prints(POP_R+6, POP_LI, "<F10> Exit menu");
    printc(POP_R+3+cpu_mode, POP_LM, '*');

    int sel = POP_R+3+cpu_mode;
    bool exit_menu = false;
    while (!exit_menu) {
        int ch = menu_key(&sel, POP_R+6);

        switch (ch) {
          case '1':
          case '2':
          case '3':
            set_cpu_mode(ch - '1');
            break;
          case '0':
            exit_menu = true;
            break;
          default:
            break;
        }
    }

    clear_screen_region(POP_REGION);
}

static void set_error_mode(error_mode_t mode)
{
    printc(POP_R+3+error_mode, POP_LM, ' ');
    error_mode = mode;
    printc(POP_R+3+error_mode, POP_LM, '*');
}

static void error_mode_menu(void)
{
    clear_screen_region(POP_REGION);
    prints(POP_R+1, POP_LM, "\xfe Error Reporting Mode \xfe");
    prints(POP_R+3, POP_LI, "<F1>  Error counts only");
    prints(POP_R+4, POP_LI, "<F2>  Error summary");
    prints(POP_R+5, POP_LI, "<F3>  Individual errors");
    prints(POP_R+6, POP_LI, "<F4>  BadRAM patterns");
    prints(POP_R+7, POP_LI, "<F5>  Linux memmap");
    prints(POP_R+8, POP_LI, "<F6>  Bad pages");
    prints(POP_R+9, POP_LI, "<F10> Exit menu");
    printc(POP_R+3+error_mode, POP_LM, '*');

    int sel = POP_R+3+error_mode;
    bool exit_menu = false;
    while (!exit_menu) {
        int ch = menu_key(&sel, POP_R+9);

        switch (ch) {
          case '1':
          case '2':
          case '3':
          case '4':
          case '5':
          case '6':
            set_error_mode(ch - '1');
            break;
          case '0':
            exit_menu = true;
            break;
          default:
            break;
        }
    }

    clear_screen_region(POP_REGION);
}

// Enables or disables the SMT sibling threads according to exclude_smtcores. Returns false if there are none.
static bool apply_smt_exclusion(void)
{
    bool found = false;
    for (int i = 1; i < num_available_cpus; i++) {
        if (smp_is_smt_sibling(i)) {
            cpu_state[i] = exclude_smtcores ? CPU_STATE_DISABLED : CPU_STATE_ENABLED;
            found = true;
        }
    }
    return found;
}

static bool set_all_cpus(cpu_state_t state, int display_offset)
{
    clear_popup_row(POP_R+16);
    for (int i = 1; i < num_available_cpus; i++) {
        cpu_state[i] = state;
        display_enabled(POP_R+13, i - display_offset, state == CPU_STATE_ENABLED);
    }
    return true;
}

static bool add_or_remove_cpu(bool add, int display_offset)
{

    display_input_message(POP_R+16, "Enter CPU #");
    int n = read_value(POP_R+16, POP_LM+11, 4, 0);
    if (n < 1 || n >= num_available_cpus) {
        display_error_message(POP_R+16, "Invalid CPU number");
        return false;
    }
    cpu_state[n] = add ? CPU_STATE_ENABLED : CPU_STATE_DISABLED;
    display_enabled(POP_R+13, n - display_offset, add);
    clear_popup_row(POP_R+16);
    return true;
}

static bool add_cpu_range(int display_offset)
{
    display_input_message(POP_R+16, "Enter first CPU #");
    int n1 = read_value(POP_R+16, POP_LM+17, 4, 0);
    if (n1 < 1 || n1 >= num_available_cpus) {
        display_error_message(POP_R+16, "Invalid CPU number");
        return false;
    }
    display_input_message(POP_R+16, "Enter last CPU #");
    int n2 = read_value(POP_R+16, POP_LM+16, 4, 0);
    if (n2 < n1 || n2 >= num_available_cpus) {
        display_error_message(POP_R+16, "Invalid CPU range");
        return false;
    }
    for (int i = n1; i <= n2; i++) {
        cpu_state[i] = CPU_STATE_ENABLED;
        display_enabled(POP_R+13, i - display_offset, true);
    }
    clear_popup_row(POP_R+16);
    return true;
}

static void display_cpu_selection(int display_offset)
{
    clear_screen_region(POP_R+12, POP_C, POP_LAST_R, POP_LAST_C);
    display_selection_header(POP_R+11, num_available_cpus - 1, display_offset);
    if (display_offset == 0) {
        printc(POP_R+13, POP_LM, 'B');
    }
    for (int i = 1; i < num_available_cpus; i++) {
        display_enabled(POP_R+13, i - display_offset, cpu_state[i] == CPU_STATE_ENABLED);
    }
}

static void cpu_selection_menu(void)
{
    int display_offset = 0;

    clear_screen_region(POP_REGION);
    prints(POP_R+1, POP_LM, "\xfe CPU Selection \xfe");
    prints(POP_R+3, POP_LI, "<F1>  Clear selection");
    prints(POP_R+4, POP_LI, "<F2>  Remove one CPU");
    prints(POP_R+5, POP_LI, "<F3>  Add one CPU");
    prints(POP_R+6, POP_LI, "<F4>  Add CPU range");
    prints(POP_R+7, POP_LI, "<F5>  Add all CPUs");
    if (cpuid_info.topology.is_hybrid) {
        if (exclude_ecores) {
            prints(POP_R+8, POP_LI, "<F6>  Include E-Cores");
        } else {
            prints(POP_R+8, POP_LI, "<F6>  Exclude E-Cores");
        }
    }
    if (smt_siblings_present) {
        if (exclude_smtcores) {
            prints(POP_R+9, POP_LI, "<F7>  Include SMT threads");
        } else {
            prints(POP_R+9, POP_LI, "<F7>  Exclude SMT threads");
        }
    }
    prints(POP_R+10, POP_LI, "<F10> Exit menu");

    display_cpu_selection(display_offset);

    int sel = POP_R+3;
    bool exit_menu = false;
    while (!exit_menu) {
        bool changed = false;
        switch (menu_key(&sel, POP_R+10)) {
          case '1':
            changed = set_all_cpus(false, display_offset);
            break;
          case '2':
            changed = add_or_remove_cpu(false, display_offset);
            break;
          case '3':
            changed = add_or_remove_cpu(true, display_offset);
            break;
          case '4':
            changed = add_cpu_range(display_offset);
            break;
          case '5':
            changed = set_all_cpus(true, display_offset);
            break;
          case '6':
            exclude_ecores = !exclude_ecores;
            prints(POP_R+8, POP_LI+6, exclude_ecores ? "Include" : "Exclude");
            break;
          case '7':
            if (smt_siblings_present) {
                exclude_smtcores = !exclude_smtcores;
                apply_smt_exclusion();
                display_cpu_selection(display_offset);
                prints(POP_R+9, POP_LI+6, exclude_smtcores ? "Include" : "Exclude");
                changed = true;
            }
            break;
          case 'l':
            if (display_offset >= SEL_W) {
                display_offset -= SEL_W;
                display_cpu_selection(display_offset);
            }
            break;
          case 'r':
            if (display_offset < (num_available_cpus - SEL_AREA)) {
                display_offset += SEL_W;
                display_cpu_selection(display_offset);
            }
            break;
          case '0':
            clear_popup_row(POP_R+14);
            exit_menu = true;
            break;
          default:
            break;
        }
        if (changed) {
            restart = true;
            changed = false;
        }
    }
    clear_screen_region(POP_REGION);
}

static void boot_options_menu(void)
{
    clear_screen_region(POP_REGION);

    int sel = POP_R+3;
    bool exit_menu = false;
    while (!exit_menu) {
        prints(POP_R+1, POP_LM, "\xfe Boot options \xfe");
        printf(POP_R+3, POP_LI, "<F1>  Boot trace %s", enable_trace ? "disable" : "enable ");
        printf(POP_R+4, POP_LI, "<F2>  ECC polling %s", enable_ecc_polling ? "disable" : "enable ");
        prints(POP_R+9, POP_LI, "<F10> Exit menu");

        switch (menu_key(&sel, POP_R+9)) {
          case '1':
            enable_trace = !enable_trace;
            break;
          case '2':
            enable_ecc_polling = !enable_ecc_polling;
            break;
          case '0':
            exit_menu = true;
            break;
          default:
            break;
        }
    }

    clear_screen_region(POP_REGION);
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void config_init(void)
{
    pm_limit_lower = 0;
    pm_limit_upper = pm_map[pm_map_size - 1].end;

    update_num_pages_to_test();

    cpu_mode = PAR;

    error_mode = ERROR_MODE_ADDRESS;

    for (int i = 0; i < MAX_CPUS; i++) {
        cpu_state[i] = CPU_STATE_ENABLED;
    }

    power_save = POWER_SAVE_HIGH;

    const boot_params_t *boot_params = (boot_params_t *)boot_params_addr;

    uintptr_t cmd_line_addr = get_cmd_line_ptr(boot_params);
    if (cmd_line_addr != 0) {
        int cmd_line_size = boot_params->cmd_line_size;
        if (cmd_line_size == 0) cmd_line_size = 255;
        cmd_line_addr = map_region(cmd_line_addr, cmd_line_size, true);
        if (cmd_line_addr != 0) {
            parse_command_line((char *)cmd_line_addr, cmd_line_size);
        }
    }

    // Serial log mode replaces the interactive serial console.
    if (enable_tty_log) {
        enable_tty = false;
    }
}

void config_menu(bool initial)
{
    save_screen_region(POP_REGION, popup_save_buffer);
    set_background_colour(palette.popup_background);
    clear_screen_region(POP_REGION);

    save_screen_region(FOOTER_KEYS, footer_save_buffer);
    set_foreground_colour(palette.footer_foreground);
    prints(ROW_FOOTER, 0, " <Up/Down> Select  <Enter> Confirm  <F10> Exit menu       ");
    set_foreground_colour(palette.popup_foreground);

    if (enable_tty) {
        tty_send_region(FOOTER_KEYS);
    }

    cpu_mode_t   old_cpu_mode   = cpu_mode;

    int sel = POP_R+3;
    int last_row = initial ? POP_R+11 : POP_R+8;
    bool exit_menu = false;
    while (!exit_menu) {
        prints(POP_R+1,  POP_LM, "\xfe Settings \xfe");
        prints(POP_R+3,  POP_LI, "<F1>  Test selection");
        prints(POP_R+4,  POP_LI, "<F2>  Address range");
        prints(POP_R+5,  POP_LI, "<F3>  CPU sequencing mode");
        prints(POP_R+6,  POP_LI, "<F4>  Error reporting mode");
        if (initial) {
            if (!smp_enabled)  set_foreground_colour(BOLD+BLACK);
            prints(POP_R+7,  POP_LI, "<F5>  CPU selection");
            if (!smp_enabled)  set_foreground_colour(palette.popup_foreground);
            printf(POP_R+8,  POP_LI, "<F6>  CPU Temperature %s", enable_temp_cpu ? "disable" : "enable ");
            printf(POP_R+9,  POP_LI, "<F7>  RAM Temperature %s", enable_temp_ram ? "disable" : "enable ");
            prints(POP_R+10, POP_LI, "<F8>  Boot options");
        } else {
            prints(POP_R+7,  POP_LI, "<F5>  Skip current test");
            if (usb_mass_storage_found || usb_hcd_available()) {
                if (usb_mass_storage_found && usb_msd_name[0]) {
                    // Truncate the drive name so the line stays inside the popup.
                    usb_msd_name[19] = '\0';
                    printf(POP_R+8,  POP_LI, "<F6>  Save to %s           ", usb_msd_name);
                } else {
                    prints(POP_R+8,  POP_LI, "<F6>  Save results to USB");
                }
                last_row = POP_R+9;
            }
        }
        prints(last_row, POP_LI, "<F10> Exit menu");

        switch (menu_key(&sel, last_row)) {
          case '1':
            test_selection_menu();
            break;
          case '2':
            address_range_menu();
            break;
          case '3':
            cpu_mode_menu();
            break;
          case '4':
            error_mode_menu();
            break;
          case '5':
            if (initial) {
                if (smp_enabled) {
                    cpu_selection_menu();
                }
            } else {
                exit_menu = true;
                bail = true;
            }
            break;
          case '6':
            if (initial) {
                enable_temp_cpu = !enable_temp_cpu;
            } else if (usb_mass_storage_found || usb_hcd_available()) {
                save_results_to_usb();
            }
            break;
          case '7':
            if (initial) {
                enable_temp_ram = !enable_temp_ram;
            }
            break;
          case '8':
            if (initial) {
                boot_options_menu();
            } else {
                exit_menu = true;
            }
            break;
          case '0':
            exit_menu = true;
            break;
          default:
            break;
        }
    }

    restore_screen_region(POP_REGION, popup_save_buffer);
    restore_screen_region(FOOTER_KEYS, footer_save_buffer);
    set_foreground_colour(palette.foreground);
    set_background_colour(palette.background);

    if (enable_tty) {
        tty_send_region(POP_REGION);
        tty_send_region(FOOTER_KEYS);
    }

    if (cpu_mode != old_cpu_mode) {
        display_cpu_topology();
        restart = true;
    }

    if (restart) {
        bail = true;
    }
}

void initial_config(void)
{
    smt_siblings_present = apply_smt_exclusion();

    display_initial_notice();

    if (num_available_cpus < 2) {
        smp_enabled = false;
    }
    if (pause_at_start) {
        char countdown[] = "Starting in 0.0s...";
        bool got_key = false;
        for (int i = 0; i < START_DELAY * 1000 && !got_key; i++) {
            if (i % 100 == 0) {
                int tenths = START_DELAY * 10 - i / 100;
                countdown[12] = '0' + tenths / 10;
                countdown[14] = '0' + tenths % 10;
                prints(ROW_MESSAGE_T + 6, (SCREEN_WIDTH - strlen(countdown)) / 2, countdown);
                splash_status(countdown);
            }
            usleep(1000);
            switch (get_key()) {
              case ESC:
                splash_end();
                clear_message_area();
                display_notice("Rebooting...");
                reboot();
                break;
              case '1':
                splash_end();
                config_menu(true);
                got_key = true;
                break;
              case '2':
                smp_enabled = !smp_enabled;
                display_initial_notice();
                i = -1;
                break;
              case ' ':
                toggle_scroll_lock();
                break;
              case '\n':
                got_key = true;
                break;
              default:
                break;
            }
        }
    }
}
