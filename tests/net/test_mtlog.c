// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <assert.h>
#include "../../lib/string.h"
#define NETWORK_FEATURES "+NETWORK +NET_RX=1 +NET_DRIVERS=intel,realtek +NET_DRIVERS_DIAGS=realtek"
#include "../../app/reports.c"
#include "../../system/net/net_internal.h"

uint32_t clks_per_msec;
bool enable_tty_log;
bool enable_net_log;
static char serial_bytes[1024], network_bytes[1024];
static size_t serial_used, network_used;
static unsigned test_flush_calls;
uint32_t net_flush(uint32_t timeout_ms)
{
    (void)timeout_ms;
    test_flush_calls++;
    return 0;
}
void net_log_record(const char *record, size_t size)
{
    memcpy(network_bytes + network_used, record, size);
    network_used += size;
    network_bytes[network_used] = 0;
}
static net_link_event_handler_t test_link_handler;
void net_set_link_event_handler(net_link_event_handler_t handler)
{
    test_link_handler = handler;
}
void net_link_event_flush(void)
{
    (void)test_link_handler;
}
static net_info_t test_net_info[2];
static size_t test_net_info_count;
size_t net_info(net_info_t *out, size_t capacity)
{
    size_t count = test_net_info_count < capacity ? test_net_info_count : capacity;
    memcpy(out, test_net_info, count * sizeof *out);
    return count;
}
bool net_info_at(size_t slot, net_info_t *out)
{
    if (!out || slot >= test_net_info_count) {
        return false;
    }
    *out = test_net_info[slot];
    return true;
}
const char *net_driver_name(uint8_t driver)
{
    return driver == NET_DRIVER_REALTEK ? "realtek" : "intel";
}
void net_diag_refresh(void)
{
}
void tty_send_string(const char *record)
{
    size_t size = strlen(record);
    memcpy(serial_bytes + serial_used, record, size);
    serial_used += size;
    serial_bytes[serial_used] = 0;
}
int main(void)
{
    enable_tty_log = true;
    enable_net_log = true;
    clks_per_msec = 0;
    log_start();
    assert(!strncmp(serial_bytes,
                    "MTLOG ts=0.0 ev=start version=" MT_VERSION "." GIT_HASH
                    " arch=x64 features=\"" NETWORK_FEATURES "\"\r\n",
                    sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    slog("test_end", " test=%i errors=%i", 3, 7);
    assert(!strncmp(serial_bytes, "MTLOG ts=0.0 ev=test_end test=3 errors=7\r\n", sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    test_net_info[0] = (net_info_t){.index = 0, .bus = 4, .device = 7, .vendor = 0x1186, .device_id = 0x4300,
                                    .revision = 0x10, .driver = NET_DRIVER_REALTEK,
                                    .state = NET_RUNNING, .link_up = true,
                                    .diag = {0x60008180, 0x000001e0, 0x010003e8, 0x796d1140,
                                             0x00000001, 0x00000002, 0x00000003, 0x00000004,
                                             0x00000005, 0x00000006, 0x00000007, 0x00000008,
                                             0x00000009, 0x0000000a, 0x0000000b, 0x0000000c}};
    test_net_info[1] = (net_info_t){.index = 1, .bus = 2, .device = 0, .vendor = 0x8086, .device_id = 0x10d3,
                                    .revision = 0, .driver = NET_DRIVER_INTEL,
                                    .state = NET_FAILED, .link_up = false};
    test_net_info_count = 2;
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(!strncmp(serial_bytes,
                    "MTLOG ts=0.0 ev=net pci=0000:04:07.0 id=1186:4300 rev=10 driver=realtek selected=1 state=2 link=1\r\n"
                    "MTLOG ts=0.0 ev=net pci=0000:04:07.0 id=1186:4300 driver=realtek diag=60008180,000001e0,010003e8,796d1140,00000001,00000002,00000003,00000004,00000005,00000006,00000007,00000008,00000009,0000000a,0000000b,0000000c\r\n"
                    "MTLOG ts=0.0 ev=net pci=0000:02:00.0 id=8086:10d3 rev=00 driver=intel selected=0 state=3 link=0\r\n",
                    sizeof serial_bytes));
    const char *diag_line = strstr(serial_bytes,
                                   "MTLOG ts=0.0 ev=net pci=0000:04:07.0 id=1186:4300 driver=realtek diag=");
    assert(diag_line);
    const char *diag_end = strstr(diag_line, "\r\n");
    assert(diag_end && (size_t)(diag_end - diag_line) < 256);
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));

    /* Words 16-31 are emitted as a separate diag2 record. */
    test_net_info[0].diag[16] = 0xdeadbeef;
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(strstr(serial_bytes, " diag2="));
    assert(strstr(serial_bytes, "deadbeef"));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));

    /* A target skipped before start reports why on the ev=net record. */
    test_net_info[0].skip = 1; /* budget */
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(strstr(serial_bytes, " state=2 link=1 skip=1\r\n"));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));

    /* A prepare rejection adds its sub-reason as skip=3,N. */
    test_net_info[0].skip = 3;
    test_net_info[0].prepare = 6; /* bridge window */
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(strstr(serial_bytes, " state=2 link=1 skip=3,6\r\n"));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    test_net_info[0].prepare = 0;

    /* A start failure reports its sub-reason. */
    test_net_info[0].skip = 4;
    test_net_info[0].start = 2; /* compatibility pool */
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(strstr(serial_bytes, " state=2 link=1 skip=4 start=2\r\n"));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    test_net_info[0].start = 0;

    /* A start failure also carries the MMIO reason on the record. */
    test_net_info[0].skip = 0;
    test_net_info[0].mmio = 3;
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(strstr(serial_bytes, " mmio=3\r\n"));
    test_net_info[0].mmio = 0;

    /* The runtime snapshot carries target mode and queue depth so a capture
     * can distinguish "no record queued" from "queued but not transmitted". */
    test_net_info[0].mode = 1; /* console */
    test_net_info[0].queue_depth = 3;
    test_net_info[0].duplicate_ip = 2;
    test_net_info[0].arp_misses = 1;
    test_net_info[0].arp_reply_drops = 3;
    test_net_info[0].tx_errors = 2;
    test_net_info[0].rx_drops = 4;
    test_net_info[0].rx_other = 5;
    test_net_info[0].link_drops = 1;
    test_net_info[0].tx_wait = 9;
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_diag_snapshot();
    assert(strstr(serial_bytes,
                  " state=2 link=1 mode=1 nbr=0 arp=0 arpmiss=1 arpdrop=3 txerr=2 rxdrop=4 rxother=5 linkdrop=1 txwait=9 q=3 lost=0 loss_ts=? dup=2\r\n"));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));

    /* Every test boundary emits a snapshot, even with an unchanged link. */
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_diag_snapshot();
    assert(strstr(serial_bytes, "ev=netdiag"));
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_diag_snapshot();
    assert(strstr(serial_bytes, "ev=netdiag"));
    enable_tty_log = false;
    serial_bytes[0] = 0;
    serial_used = 0;
    network_used = 0;
    slog("error", " addr=0x%x expect=0x%x actual=0x%x", (uintptr_t)0x123, (uintptr_t)0x456, (uintptr_t)0x789);
    assert(!serial_bytes[0]);
    assert(!strncmp(network_bytes, "MTLOG ts=0.0 ev=error addr=0x123 expect=0x456 actual=0x789\r\n",
                    sizeof network_bytes));

    enable_tty_log = true;
    clks_per_msec = 1;
    log_running = true;
    log_test_started = true;
    log_start_ms = 1000;
    memset(log_link_up_logged, 0, sizeof log_link_up_logged);
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;

    net_link_event_t link = {.index = 0, .bus = 1, .device = 0, .function = 0,
                             .vendor = 0x8086, .device_id = 0x1528,
                             .driver = NET_DRIVER_REALTEK,
                             .up = true, .time_ms = 8400, .seq = 1};
    net_log_link_event(&link);
    assert(!strncmp(serial_bytes,
                    "MTLOG ts=7.4 ev=netlinkup pci=0000:01:00.0 id=8086:1528 driver=realtek link_ms=7400\r\n",
                    sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));

    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    link.up = false;
    link.time_ms = 9500;
    link.seq = 2;
    net_log_link_event(&link);
    assert(!strncmp(serial_bytes,
                    "MTLOG ts=8.5 ev=netlinkdown pci=0000:01:00.0 id=8086:1528 driver=realtek link_ms=8500\r\n",
                    sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));

    /* A sub-second flap is suppressed but still updates the tracked state. */
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    link.up = true;
    link.time_ms = 9600;
    link.seq = 3;
    net_log_link_event(&link);
    assert(!serial_bytes[0]);
    assert(log_link_up_logged[0]);

    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_test_started = false;
    link.index = 1;
    link.up = true;
    link.time_ms = 10000;
    link.seq = 3;
    net_log_link_event(&link);
    assert(!serial_bytes[0]);
    assert(!network_bytes[0]);

    link.up = false;
    link.time_ms = 10100;
    link.seq = 4;
    net_log_link_event(&link);
    assert(!serial_bytes[0]);
    assert(!network_bytes[0]);
}
