// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester.

#include "cpuinfo.h"
#include "tsc.h"
#include "heap.h"
#include "hwctrl.h"
#include "memctrl.h"
#include "pmem.h"
#include "rtc.h"
#include "serial.h"
#include "net/net.h"
#include "net/net_internal.h"
#include "smbios.h"
#include "smp.h"
#include "spd.h"
#include "usbhcd.h"
#include "usbmsd.h"
#include "fat32.h"

#include "config.h"

#include "display.h"
#include "error.h"
#include "test.h"
#include "tests.h"

#include "string.h"
#include "unistd.h"

#include "reports.h"

#include "build_version.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define RESULTS_BUF_SIZE    8192

#define POP_R       3
#define POP_C       21
#define POP_W       38
#define POP_LI      (POP_C + 5)

#define MILLISEC    1000
#define NET_LINK_EVENT_MIN_MS 1000

#define LOG_INTERVAL     10  // Seconds between serial log progress lines.

#if defined(__x86_64__)
#define SLOG_ARCH   "x64"
#elif defined(__i386__)
#define SLOG_ARCH   "x32"
#elif defined(__loongarch_lp64)
#define SLOG_ARCH   "la64"
#elif defined(__aarch64__)
#define SLOG_ARCH   "arm64"
#endif

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// Minimal buffer printf supporting %s, %i, %u, %x with field width.
// %u and %x consume a uintptr_t argument - cast at every call site: on x86_64
// the upper half of a default-promoted 32-bit vararg register is undefined.

static char *buf_end;

static char *buf_append_char(char *pos, char c)
{
    if (pos < buf_end) {
        *pos = c;
    }
    return pos + 1;
}

static char *buf_append_str(char *pos, const char *s)
{
    while (*s) {
        pos = buf_append_char(pos, *s++);
    }
    return pos;
}

static char *buf_append_uint(char *pos, uintptr_t value, int base, int min_width)
{
    char digits[20];
    int len = 0;

    if (value == 0) {
        digits[len++] = '0';
    } else {
        while (value > 0) {
            int d = value % base;
            digits[len++] = d < 10 ? '0' + d : 'a' + d - 10;
            value /= base;
        }
    }

    // Pad with leading zeros.
    while (len < min_width) {
        digits[len++] = '0';
    }

    // Output in reverse.
    for (int i = len - 1; i >= 0; i--) {
        pos = buf_append_char(pos, digits[i]);
    }
    return pos;
}

static char *buf_append_int(char *pos, int value, int min_width)
{
    if (value < 0) {
        pos = buf_append_char(pos, '-');
        value = -value;
        if (min_width > 0) min_width--;
    }
    return buf_append_uint(pos, value, 10, min_width);
}

static char *buf_vprintf(char *pos, const char *fmt, va_list args)
{
    while (*fmt) {
        if (*fmt != '%') {
            pos = buf_append_char(pos, *fmt++);
            continue;
        }
        fmt++;

        // Parse width.
        int width = 0;
        bool pad_zero = (*fmt == '0');
        if (pad_zero) fmt++;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }

        switch (*fmt) {
          case 's':
            pos = buf_append_str(pos, va_arg(args, const char *));
            break;
          case 'i':
            pos = buf_append_int(pos, va_arg(args, int), pad_zero ? width : 1);
            break;
          case 'u':
            pos = buf_append_uint(pos, va_arg(args, uintptr_t), 10, pad_zero ? width : 1);
            break;
          case 'x':
            pos = buf_append_uint(pos, va_arg(args, uintptr_t), 16, pad_zero ? width : 1);
            break;
          case '%':
            pos = buf_append_char(pos, '%');
            break;
          default:
            pos = buf_append_char(pos, *fmt);
            break;
        }
        if (*fmt) fmt++;
    }

    return pos;
}

VARARGS_NO_FP
static char *buf_printf(char *pos, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    pos = buf_vprintf(pos, fmt, args);
    va_end(args);
    return pos;
}

// Extract the description text from between the brackets, trailing spaces trimmed.
static int test_desc_text(int n, const char **text)
{
    const char *start = test_list[n].description;
    if (*start == '[') start++;
    int len = 0;
    while (start[len] && start[len] != ']') len++;
    while (len > 0 && start[len - 1] == ' ') len--;
    *text = start;
    return len;
}

static int format_results(char *buf, int bufsize)
{
    buf_end = buf + bufsize - 1;
    char *pos = buf;

    pos = buf_printf(pos, "Memtest86+ v" MT_VERSION " Report\r\n");
    pos = buf_printf(pos, "=======================\r\n\r\n");

    // Date & time from RTC (x86 ISA CMOS only).
    rtc_time_t now;
    if (rtc_get_time(&now)) {
        pos = buf_printf(pos, "Date: %04i-%02i-%02i %02i:%02i:%02i\r\n",
                         now.year, now.month, now.day, now.hour, now.min, now.sec);
        pos = buf_printf(pos, "\r\n");
    }

    // System info.
    if (cpu_model) {
        pos = buf_printf(pos, "CPU: %s\r\n", cpu_model);
    }

    // Motherboard (DMI) info.
    const char *board_mfg, *board_prod;
    get_smbios_board_info(&board_mfg, &board_prod);
    if (board_mfg && board_prod) {
        pos = buf_printf(pos, "Motherboard: %s %s\r\n", board_mfg, board_prod);
    }

    const char *bios_version, *bios_date;
    get_smbios_bios_info(&bios_version, &bios_date);
    if (bios_version) {
        pos = buf_printf(pos, bios_date ? "BIOS: %s (%s)\r\n" : "BIOS: %s\r\n", bios_version, bios_date);
    }

    const char *system_serial, *baseboard_serial;
    get_smbios_serial_info(&system_serial, &baseboard_serial);
    if (system_serial) {
        pos = buf_printf(pos, "System Serial: %s\r\n", system_serial);
    }
    if (baseboard_serial) {
        pos = buf_printf(pos, "Baseboard Serial: %s\r\n", baseboard_serial);
    }

    pos = buf_printf(pos, "Memory: %u MB\r\n", (uintptr_t)(num_pm_pages / 256));

    // IMC or RAM spec line.
    if (imc.freq) {
        if (imc.type[3] == '5' || imc.type[0] == 'L') {     // DDR5 or LPDDR
            pos = buf_printf(pos, "IMC: %s-%u / CAS %u%s-%u-%u-%u\r\n",
                             imc.type, (uintptr_t)imc.freq, (uintptr_t)imc.tCL,
                             imc.tCL_dec ? ".5" : "",
                             (uintptr_t)imc.tRCD, (uintptr_t)imc.tRP, (uintptr_t)imc.tRAS);
        } else {
            pos = buf_printf(pos, "IMC: %uMHz (%s-%u) CAS %u%s-%u-%u-%u\r\n",
                             (uintptr_t)(imc.freq / 2), imc.type, (uintptr_t)imc.freq,
                             (uintptr_t)imc.tCL, imc.tCL_dec ? ".5" : "",
                             (uintptr_t)imc.tRCD, (uintptr_t)imc.tRP, (uintptr_t)imc.tRAS);
        }
    } else if (ram.freq > 0 && ram.tCL > 0) {
        if (ram.freq <= 166) {
            pos = buf_printf(pos, "RAM: %uMHz (%s PC%u) CAS %u-%u-%u-%u\r\n",
                             (uintptr_t)ram.freq, ram.type, (uintptr_t)ram.freq,
                             (uintptr_t)ram.tCL,
                             (uintptr_t)ram.tRCD, (uintptr_t)ram.tRP, (uintptr_t)ram.tRAS);
        } else {
            pos = buf_printf(pos, "RAM: %uMHz (%s-%u) CAS %u%s-%u-%u-%u\r\n",
                             (uintptr_t)(ram.freq / 2), ram.type, (uintptr_t)ram.freq,
                             (uintptr_t)ram.tCL, ram.tCL_dec ? ".5" : "",
                             (uintptr_t)ram.tRCD, (uintptr_t)ram.tRP, (uintptr_t)ram.tRAS);
        }
    }

    pos = buf_printf(pos, "\r\n");

    // SPD information (from boot-time cache).
    pos = buf_printf(pos, "Memory SPD Information:\r\n");
    bool found_spd = false;
    for (int i = 0; i < MAX_SPD_SLOT; i++) {
        const spd_info *spdi = &spd_slot_cache[i];
        if (!spdi->isValid) continue;

        found_spd = true;
        pos = buf_printf(pos, "  Slot %i: %u MB %s-%u",
                         spdi->slot_num, (uintptr_t)spdi->module_size,
                         spdi->type, (uintptr_t)spdi->freq);

        if (spdi->hasBadCRC) {
            pos = buf_printf(pos, " [BAD CRC]");
        }

        if (spdi->hasECC) {
            pos = buf_printf(pos, " ECC");
        }

        const char *mfg = get_jep106_name(spdi->jedec_code);
        if (mfg) {
            pos = buf_printf(pos, " - %s", mfg);
        } else if (spdi->jedec_code != 0) {
            pos = buf_printf(pos, " - Unknown (0x%x)", (uintptr_t)spdi->jedec_code);
        }

        if (spdi->sku[0]) {
            pos = buf_printf(pos, " %s", spdi->sku);
        }

        pos = buf_printf(pos, "\r\n");
    }
    if (!found_spd) {
        pos = buf_printf(pos, "  No SPD data available\r\n");
    }
    pos = buf_printf(pos, "\r\n");

    // Per-test results.
    pos = buf_printf(pos, "Per-Test Results:\r\n");
    for (int i = 0; i < NUM_TEST_PATTERNS; i++) {
        if (!test_list[i].enabled) {
            continue;
        }
        const char *start;
        int len = test_desc_text(i, &start);

        pos = buf_printf(pos, "  Test %02i: [", i);
        for (int j = 0; j < len; j++) {
            pos = buf_append_char(pos, start[j]);
        }
        for (int j = len; j < 38; j++) {
            pos = buf_append_char(pos, ' ');
        }
        pos = buf_printf(pos, "]  Errors: %i\r\n", test_list[i].errors);
    }
    pos = buf_printf(pos, "\r\n");

    // Test summary.
    pos = buf_printf(pos, "Passes completed: %i\r\n", pass_num);
    pos = buf_printf(pos, "Errors: %u\r\n", (uintptr_t)error_count);
    pos = buf_printf(pos, "ECC Errors: %u\r\n", (uintptr_t)error_count_cecc);
    pos = buf_printf(pos, "\r\n");

    // Elapsed time.
    int elapsed_secs = 0;
    if (clks_per_msec > 0 && run_start_time > 0) {
        elapsed_secs = (int)((get_tsc() - run_start_time) / (1000 * (uint64_t)clks_per_msec));
    }
    int el_hours = elapsed_secs / 3600;
    int el_mins  = (elapsed_secs % 3600) / 60;
    int el_secs  = elapsed_secs % 60;

    // Status.
    if (pass_num == 0) {
        pos = buf_printf(pos, "Final Result: In progress (running for %02i:%02i:%02i)\r\n",
                         el_hours, el_mins, el_secs);
    } else if (error_count == 0) {
        pos = buf_printf(pos, "Final Result: PASS (running for %02i:%02i:%02i)\r\n",
                         el_hours, el_mins, el_secs);
    } else {
        pos = buf_printf(pos, "Final Result: FAIL (running for %02i:%02i:%02i)\r\n",
                         el_hours, el_mins, el_secs);
    }

    // Null-terminate.
    if (pos >= buf_end) pos = buf_end;
    *pos = '\0';

    return (int)(pos - buf);
}

//------------------------------------------------------------------------------
// Serial Log
//------------------------------------------------------------------------------

#ifndef NETWORK_FEATURES
#define NETWORK_FEATURES ""
#endif

static char     slog_buf[256];

_Static_assert(sizeof("MTLOG ts=184467440737095516.9 ev=start version=" MT_VERSION "." GIT_HASH
                      " arch=" SLOG_ARCH " features=\"" NETWORK_FEATURES "\"") - 1
               <= sizeof(slog_buf) - 3,
               "ev=start record exceeds slog_buf");

static uint64_t log_start_time = 0;
static uint32_t log_start_ms   = 0;
static uint64_t next_log_time  = 0;
static bool     log_running    = false;
static bool     log_error_seen = false;
static bool     log_test_started = false;
static bool     log_link_up_logged[NET_INFO_MAX];
static uint32_t log_link_ms[NET_INFO_MAX];

static void slog_end(char *pos);

// Start a log line at the given millisecond offset from log_start().
static char *slog_begin_at(uint32_t relative_ms, const char *event)
{
    uintptr_t ds = relative_ms / 100;

    buf_end = slog_buf + sizeof(slog_buf) - 3;  // Reserve space for CR, LF, NUL.

    return buf_printf(slog_buf, "MTLOG ts=%u.%u ev=%s", ds / 10, ds % 10, event);
}

// Start a log line with the "MTLOG ts=<sec>.<decisec> ev=<event>" prefix.
static char *slog_begin(const char *event)
{
    uint32_t relative_ms = 0;

    if (clks_per_msec > 0) {
        relative_ms = (uint32_t)((get_tsc() - log_start_time) / (uint64_t)clks_per_msec);
    }
    return slog_begin_at(relative_ms, event);
}

/* pci=0000:BB:DD.F id=VVVV:DDDD */
static char *log_net_pci_fields(char *pos, uint8_t bus, uint8_t device,
                                uint8_t function, uint16_t vendor, uint16_t device_id)
{
    return buf_printf(pos, " pci=0000:%02x:%02x.%x id=%04x:%04x",
                      (uintptr_t)bus, (uintptr_t)device, (uintptr_t)function,
                      (uintptr_t)vendor, (uintptr_t)device_id);
}

void net_log_link_event(const net_link_event_t *event)
{
    if (!log_running || clks_per_msec == 0 || !event) return;
    if (event->index >= NET_INFO_MAX) return;
    if (event->time_ms < log_start_ms) return;

    if (event->up) {
        if (!log_test_started || log_link_up_logged[event->index]) return;
        log_link_up_logged[event->index] = true;
    } else {
        log_link_up_logged[event->index] = false;
        if (!log_test_started) return;
    }
    /* Keep the tracked state above current, but do not let a flapping
     * link flood the queue with transition records. */
    if (log_link_ms[event->index] &&
        event->time_ms - log_link_ms[event->index] < NET_LINK_EVENT_MIN_MS) {
        return;
    }
    log_link_ms[event->index] = event->time_ms;

    uint32_t relative_ms = event->time_ms - log_start_ms;
    char *pos = slog_begin_at(relative_ms, event->up ? "netlinkup" : "netlinkdown");
    pos = log_net_pci_fields(pos, event->bus, event->device, event->function,
                             event->vendor, event->device_id);
    pos = buf_printf(pos, " driver=%s link_ms=%u", net_driver_name(event->driver),
                     (uintptr_t)relative_ms);
    slog_end(pos);
}

static void slog_end(char *pos)
{
    /* buf_end sits three bytes before the buffer end, leaving room for the
     * CR, LF and NUL written below. */
    if (pos > buf_end) pos = buf_end;
    *pos++ = '\r';
    *pos++ = '\n';
    *pos   = '\0';
    if (enable_tty_log) tty_send_string(slog_buf);
    net_log_record(slog_buf, pos - slog_buf);
}

// Emit a complete log line in one call.
VARARGS_NO_FP
static void slog(const char *event, const char *fmt, ...)
{
    char *pos = slog_begin(event);

    va_list args;
    va_start(args, fmt);
    pos = buf_vprintf(pos, fmt, args);
    va_end(args);

    slog_end(pos);
}

static int slog_pct(uint64_t ticks, uint64_t total)
{
    if (total <= 0) return 0;
    if (ticks >= total) return 100;
    // The pre-clamp keeps the 100 * ticks product within 64 bits.
    return (int)((100 * ticks) / total);
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void save_results_to_usb(void)
{
    bool reenumerated = false;

    // The drive may have been plugged in or replugged after boot - check for it now. This must be
    // done before the heap mark below is recorded, so that anything allocated for a
    // newly found drive is not freed when the save completes.
  restart:
    prints(POP_R+14, POP_LI, usb_mass_storage_found ? "Checking USB drive...       " : "Scanning for USB drive...   ");
    (void)usb_scan_for_msd();

    // Save heap state so we can free everything when done.
    uintptr_t heap_lm_mark = heap_mark(HEAP_TYPE_LM_1);

    prints(POP_R+14, POP_LI, "Searching for USB drive...  ");

    // Find a mass storage device.
    usb_msd_t msd;
    if (!find_usb_mass_storage(&msd)) {
        prints(POP_R+14, POP_LI, "No USB drive found.         ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    prints(POP_R+14, POP_LI, "Initializing USB drive...   ");

    if (!msd_init(&msd)) {
        // A port reset + re-enumeration is the last-resort recovery for a wedged drive, so retry once.
        if (!reenumerated && msd.hcd->methods->scan_for_msd != NULL) {
            reenumerated = true;
            usb_forget_msd();
            goto restart;
        }
        prints(POP_R+14, POP_LI, "USB drive init failed.      ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    // Allocate a sector buffer.
    uintptr_t sec_buf_addr = heap_alloc(HEAP_TYPE_LM_1, msd.block_size, 64);
    if (sec_buf_addr == 0) {
        prints(POP_R+14, POP_LI, "Memory allocation failed.   ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    prints(POP_R+14, POP_LI, "Mounting FAT32 filesystem...");

    fat32_fs_t fs;
    if (!fat32_mount(&fs, &msd, (uint8_t *)sec_buf_addr)) {
        prints(POP_R+14, POP_LI, "No FAT32 filesystem found.  ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    // Generate filename.
    char filename[12];
    if (!fat32_next_filename(&fs, filename)) {
        prints(POP_R+14, POP_LI, "All filename slots full.    ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    // Format results into a buffer.
    uintptr_t res_buf_addr = heap_alloc(HEAP_TYPE_LM_1, RESULTS_BUF_SIZE, 64);
    if (res_buf_addr == 0) {
        prints(POP_R+14, POP_LI, "Memory allocation failed.   ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    char *results_buf = (char *)res_buf_addr;
    int results_len = format_results(results_buf, RESULTS_BUF_SIZE);

    // Build display filename with dot: "MT86P_NN.TXT"
    char display_name[16];
    memcpy(display_name, filename, 8);
    display_name[8] = '.';
    display_name[9] = 'T';
    display_name[10] = 'X';
    display_name[11] = 'T';
    display_name[12] = '\0';

    printf(POP_R+14, POP_LI, "Writing %s...        ", display_name);

    if (!fat32_write_file(&fs, filename, results_buf, results_len)) {
        prints(POP_R+14, POP_LI, "Write failed!               ");
        usleep(2000 * MILLISEC);
        goto cleanup;
    }

    printf(POP_R+14, POP_C + (POP_W - 31) / 2, "Saved %s successfully.", display_name);
    usleep(2000 * MILLISEC);

cleanup:
    // Re-arm keyboard interrupt TRBs that may have been consumed
    // by the bulk transfer event handling.
    usb_rearm_keyboards();
    heap_rewind(HEAP_TYPE_LM_1, heap_lm_mark);
}

void log_start(void)
{
    if (!enable_tty_log && !enable_net_log) return;

    if (clks_per_msec > 0) {
        log_start_time = get_tsc();
        log_start_ms = (uint32_t)(log_start_time / clks_per_msec);
    } else {
        log_start_time = 0;
        log_start_ms = 0;
    }
    log_test_started = false;
    memset(log_link_up_logged, 0, sizeof(log_link_up_logged));
    memset(log_link_ms, 0, sizeof(log_link_ms));

    slog("start", " version=" MT_VERSION "." GIT_HASH " arch=" SLOG_ARCH
                   " features=\"" NETWORK_FEATURES "\"");
}

static char *log_net_pci(char *pos, const net_info_t *net)
{
    return log_net_pci_fields(pos, net->bus, net->device, net->function,
                              net->vendor, net->device_id);
}

/* The diag records and netdiag line put driver= after the PCI identity. */
static char *log_net_prefix(char *pos, const net_info_t *net)
{
    pos = log_net_pci(pos, net);
    return buf_printf(pos, " driver=%s", net_driver_name(net->driver));
}

#if CONFIG_NET_DIAGS
/* Append a comma-separated run of diagnostic words. */
static char *log_net_diag_words(char *pos, const uint32_t *diag, unsigned first, unsigned last)
{
    for (unsigned word = first; word < last; word++) {
        pos = buf_printf(pos, word == first ? "%08x" : ",%08x", (uintptr_t)diag[word]);
    }
    return pos;
}
#endif

static void log_net_info(void)
{
    net_info_t net;
    for (size_t i = 0; net_info_at(i, &net); i++) {
        char *pos = slog_begin("net");
        pos = log_net_pci(pos, &net);
        pos = buf_printf(pos, " rev=%02x driver=%s selected=%i state=%i link=%i",
             (uintptr_t)net.revision, net_driver_name(net.driver),
             net.state == NET_RUNNING ? 1 : 0,
             (int)net.state, net.link_up ? 1 : 0);
        if (net.skip) {
            if (net.prepare) {
                pos = buf_printf(pos, " skip=%i,%i",
                                 (uintptr_t)net.skip, (uintptr_t)net.prepare);
            } else {
                pos = buf_printf(pos, " skip=%i", (uintptr_t)net.skip);
            }
        }
        if (net.start) {
            pos = buf_printf(pos, " start=%i", (uintptr_t)net.start);
        }
        if (net.mmio) {
            pos = buf_printf(pos, " mmio=%i", (uintptr_t)net.mmio);
        }
        slog_end(pos);
#if CONFIG_NET_DIAGS
        bool any = false;
        for (unsigned word = 0; word < NET_DIAG_WORDS; word++) {
            any |= net.diag[word] != 0;
        }
        if (any) {
            pos = slog_begin("net");
            pos = log_net_prefix(pos, &net);
            pos = buf_printf(pos, " diag=");
            pos = log_net_diag_words(pos, net.diag, 0, 16);
            slog_end(pos);
        }
        bool any2 = false;
        for (unsigned word = 16; word < NET_DIAG_WORDS; word++) {
            any2 |= net.diag[word] != 0;
        }
        if (any2) {
            pos = slog_begin("net");
            pos = log_net_prefix(pos, &net);
            pos = buf_printf(pos, " diag2=");
            pos = log_net_diag_words(pos, net.diag, 16, 32);
            slog_end(pos);
        }
#endif
        if (net.index < NET_INFO_MAX) {
            log_link_up_logged[net.index] = net.link_up;
        }
    }
}

/* Runtime snapshot: refresh driver diagnostics so a record shows TX/queue
 * state after real traffic, not just the post-open snapshot. */
static void log_net_diag_snapshot(void)
{
    net_diag_refresh();
    net_info_t net;
    for (size_t i = 0; net_info_at(i, &net); i++) {
        /* Only configured targets matter here; the start ev=net record
         * already describes the unconfigured controllers. */
        if (net.mode == NET_MODE_UNSET) {
            continue;
        }
        char *pos = slog_begin("netdiag");
        pos = log_net_prefix(pos, &net);
#if CONFIG_NET_RX
        pos = buf_printf(pos, " state=%i link=%i mode=%i nbr=%i arp=%u arpmiss=%u",
             (int)net.state, net.link_up ? 1 : 0, (int)net.mode,
             net.neighbor_valid ? 1 : 0,
             (uintptr_t)net.arp_retries, (uintptr_t)net.arp_misses);
        pos = buf_printf(pos, " arpdrop=%u", (uintptr_t)net.arp_reply_drops);
        pos = buf_printf(pos, " txerr=%u rxdrop=%u rxother=%u linkdrop=%u txwait=%u q=%u lost=%u loss_ts=",
             (uintptr_t)net.tx_errors, (uintptr_t)net.rx_drops,
             (uintptr_t)net.rx_other, (uintptr_t)net.link_drops, (uintptr_t)net.tx_wait,
             (uintptr_t)net.queue_depth,
             (uintptr_t)net.records_lost);
#else
        pos = buf_printf(pos, " state=%i link=%i mode=%i nbr=%i arp=%u arpmiss=%u txerr=%u rxdrop=%u rxother=%u linkdrop=%u txwait=%u q=%u lost=%u loss_ts=",
             (int)net.state, net.link_up ? 1 : 0, (int)net.mode,
             net.neighbor_valid ? 1 : 0,
             (uintptr_t)net.arp_retries, (uintptr_t)net.arp_misses,
             (uintptr_t)net.tx_errors, (uintptr_t)net.rx_drops,
             (uintptr_t)net.rx_other, (uintptr_t)net.link_drops, (uintptr_t)net.tx_wait,
             (uintptr_t)net.queue_depth,
             (uintptr_t)net.records_lost);
#endif
        if (net.loss_ts_valid) {
            pos = buf_printf(pos, "%u.%u", (uintptr_t)(net.loss_ts_ds / 10),
                             (uintptr_t)(net.loss_ts_ds % 10));
        } else {
            pos = buf_printf(pos, "?");
        }
        if (net.drain_incomplete) {
            pos = buf_printf(pos, " drain=pending");
        }
        if (net.duplicate_ip) {
            pos = buf_printf(pos, " dup=%u", (uintptr_t)net.duplicate_ip);
        }
        slog_end(pos);
    }
#if CONFIG_NET_DIAGS
    /* Queue the compact state lines for every target before the bulky
     * diagnostic records, so a nearly full queue keeps the useful ones. */
    for (size_t i = 0; net_info_at(i, &net); i++) {
        if (net.mode == NET_MODE_UNSET) {
            continue;
        }
        bool any = false;
        for (unsigned word = 0; word < NET_DIAG_WORDS; word++) {
            any |= net.diag[word] != 0;
        }
        if (any) {
            char *pos = slog_begin("netdiag");
            pos = log_net_prefix(pos, &net);
            pos = buf_printf(pos, " diag=");
            pos = log_net_diag_words(pos, net.diag, 0, 16);
            slog_end(pos);
        }
        bool any2 = false;
        for (unsigned word = 16; word < NET_DIAG_WORDS; word++) {
            any2 |= net.diag[word] != 0;
        }
        if (any2) {
            char *pos = slog_begin("netdiag");
            pos = log_net_prefix(pos, &net);
            pos = buf_printf(pos, " diag2=");
            pos = log_net_diag_words(pos, net.diag, 16, 32);
            slog_end(pos);
        }
    }
#endif
}

#define NET_LOG_FLUSH_MS 100

void log_run_start(void)
{
    if (!enable_tty_log && !enable_net_log) return;

    rtc_time_t now;
    if (rtc_get_time(&now)) {
        slog("info", " rtc=\"%04i-%02i-%02i %02i:%02i:%02i\"", now.year, now.month, now.day, now.hour, now.min, now.sec);
    }

    if (cpu_model) {
        slog("info", " cpu=\"%s\"", cpu_model);
    }

    const char *board_mfg, *board_prod;
    get_smbios_board_info(&board_mfg, &board_prod);
    if (board_mfg && board_prod) {
        slog("info", " board=\"%s %s\"", board_mfg, board_prod);
    }

    const char *system_serial, *baseboard_serial;
    get_smbios_serial_info(&system_serial, &baseboard_serial);
    if (system_serial) {
        slog("info", " sys_serial=\"%s\"", system_serial);
    }
    if (baseboard_serial) {
        slog("info", " board_serial=\"%s\"", baseboard_serial);
    }

    slog("info", " mem_mb=%u", (uintptr_t)(num_pm_pages / 256));

    if (imc.freq) {
        slog("info", " imc=%s-%u cas=%u%s-%u-%u-%u",
             imc.type, (uintptr_t)imc.freq, (uintptr_t)imc.tCL, imc.tCL_dec ? ".5" : "",
             (uintptr_t)imc.tRCD, (uintptr_t)imc.tRP, (uintptr_t)imc.tRAS);
    } else if (ram.freq > 0 && ram.tCL > 0) {
        slog("info", " ram=%s-%u cas=%u%s-%u-%u-%u",
             ram.type, (uintptr_t)ram.freq, (uintptr_t)ram.tCL, ram.tCL_dec ? ".5" : "",
             (uintptr_t)ram.tRCD, (uintptr_t)ram.tRP, (uintptr_t)ram.tRAS);
    }

    /* Emit the network inventory before the SPD records so a full queue
     * cannot evict the interface list. */
    if (enable_net_log) {
        net_flush(NET_LOG_FLUSH_MS);
    }
    log_net_info();

    for (int i = 0; i < MAX_SPD_SLOT; i++) {
        const spd_info *spdi = &spd_slot_cache[i];
        if (!spdi->isValid) continue;

        char *pos = slog_begin("spd");
        pos = buf_printf(pos, " slot=%i size_mb=%u type=%s freq=%u ecc=%i",
                         spdi->slot_num, (uintptr_t)spdi->module_size,
                         spdi->type, (uintptr_t)spdi->freq, spdi->hasECC ? 1 : 0);

        const char *mfg = get_jep106_name(spdi->jedec_code);
        if (mfg) {
            pos = buf_printf(pos, " mfg=\"%s\"", mfg);
        } else if (spdi->jedec_code != 0) {
            pos = buf_printf(pos, " mfg_id=0x%x", (uintptr_t)spdi->jedec_code);
        }

        if (spdi->sku[0]) {
            pos = buf_printf(pos, " sku=\"%s\"", spdi->sku);
        }
        slog_end(pos);
    }

    log_running = true;
    net_link_event_flush();
}

void log_event(log_event_t event)
{
    if (!log_running) return;

    // The first test boundary starts the sticky down-event window. Set this
    // before flushing so a transition at the boundary is not discarded.
    if (event == LOG_TEST_START) {
        log_test_started = true;
    }

    if (enable_net_log) {
        (void)net_flush(0);
    }

    net_link_event_flush();

    switch (event) {
      case LOG_PASS_START:
        slog("pass_start", " pass=%i", pass_num);
        break;
      case LOG_PASS_END:
        slog("pass_end", " pass=%i errors=%u status=%s",
             pass_num, (uintptr_t)error_count, error_count == 0 ? "pass" : "fail");
        log_net_diag_snapshot();
        break;
      case LOG_TEST_START: {
        log_error_seen = false;
        const char *text;
        int len = test_desc_text(test_num, &text);
        char name[sizeof(test_list[0].description)];
        if (len >= (int)sizeof name) {
            len = sizeof name - 1;
        }
        memcpy(name, text, len);
        name[len] = '\0';
        slog("test_start", " test=%i name=\"%s\"", test_num, name);
        break;
      }
      case LOG_TEST_END:
        slog("test_end", " test=%i errors=%i", test_num, test_list[test_num].errors);
        log_net_diag_snapshot();
        break;
    }
}

void log_wave_bind(int wave, unsigned int num_contexts)
{
    if (!log_running) return;
    slog("wave_bind", " wave=%i contexts=%u", wave, num_contexts);
}

void log_context_end(int wave, int context, int domain, int status)
{
    if (!log_running) return;
    slog("context_end", " wave=%i context=%i domain=%i status=%i",
         wave, context, domain, status);
}

void log_tick(void)
{
    if (!log_running) return;
    net_link_event_flush();
    if (clks_per_msec == 0) return;

    uint64_t now = get_tsc();
    if (now < next_log_time) return;
    next_log_time = now + LOG_INTERVAL * 1000 * (uint64_t)clks_per_msec;

    // The screen's progress, from the display's tick counters.
    pass_type_t pass_type = (pass_num == 0) ? FAST_PASS : FULL_PASS;

    if (VMEM_MAX_CONTEXTS > 1 && numa_run_active) {
        // jobs= is active/total, like the screen's Testing line.
        slog("tick", " pass=%i pass_pct=%i test=%i test_pct=%i jobs=%u/%u errors=%u",
             pass_num, slog_pct(pass_ticks, ticks_per_pass[pass_type]),
             test_num, slog_pct(test_ticks, ticks_per_test[pass_type][test_num]),
             (uintptr_t)numa_active_jobs(), (uintptr_t)num_bound_execution_contexts,
             (uintptr_t)error_count);
        return;
    }

    slog("tick", " pass=%i pass_pct=%i test=%i test_pct=%i errors=%u",
         pass_num, slog_pct(pass_ticks, ticks_per_pass[pass_type]),
         test_num, slog_pct(test_ticks, ticks_per_test[pass_type][test_num]),
         (uintptr_t)error_count);
}

void log_error(const char *type, testword_t page, testword_t offset, testword_t expect, testword_t actual)
{
    if (!log_running || log_error_seen) return;

    log_error_seen = true;

    slog("error", " type=%s test=%i cpu=%i addr=0x%x%03x expect=0x%x actual=0x%x",
         type, test_num, smp_my_cpu_num(),
         (uintptr_t)page, (uintptr_t)offset, (uintptr_t)expect, (uintptr_t)actual);
}

#define NET_LOG_DONE_FLUSH_MS 1000

void log_complete(void)
{
    net_link_event_flush();
    slog("done", " passes=%i status=%s", pass_num + 1, error_count == 0 ? "pass" : "fail");
    net_flush(NET_LOG_DONE_FLUSH_MS);
    if (enable_tty_log) usleep(100 * MILLISEC);
}
