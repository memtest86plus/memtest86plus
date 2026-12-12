// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <assert.h>
#include "../../lib/string.h"
#include "../../app/reports.c"
#include "../../system/net/net_internal.h"

uint32_t clks_per_msec;
bool enable_tty_log;
bool enable_net_log;
static char serial_bytes[512], network_bytes[512];
static size_t serial_used, network_used;
void net_log_record(const char *record, size_t size)
{
    memcpy(network_bytes + network_used, record, size);
    network_used += size;
    network_bytes[network_used] = 0;
}
static net_info_t test_net_info[2];
static size_t test_net_info_count;
size_t net_info(net_info_t *out, size_t capacity)
{
    size_t count = test_net_info_count < capacity ? test_net_info_count : capacity;
    memcpy(out, test_net_info, count * sizeof *out);
    return count;
}
const char *net_driver_name(uint8_t driver)
{
    return driver == NET_DRIVER_REALTEK ? "realtek" : "intel";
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
    slog("test_end", " test=%i errors=%i", 3, 7);
    assert(!strncmp(serial_bytes, "MTLOG ts=0.0 ev=test_end test=3 errors=7\r\n", sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    test_net_info[0] = (net_info_t){.bus = 4, .device = 7, .vendor = 0x1186, .device_id = 0x4300,
                                    .revision = 0x10, .driver = NET_DRIVER_REALTEK, .selected = true};
    test_net_info[1] = (net_info_t){.bus = 2, .device = 0, .vendor = 0x8086, .device_id = 0x10d3,
                                    .revision = 0, .driver = NET_DRIVER_INTEL, .selected = false};
    test_net_info_count = 2;
    memset(serial_bytes, 0, sizeof serial_bytes);
    memset(network_bytes, 0, sizeof network_bytes);
    serial_used = network_used = 0;
    log_net_info();
    assert(!strncmp(serial_bytes,
                    "MTLOG ts=0.0 ev=net pci=0000:04:07.0 id=1186:4300 rev=10 driver=realtek selected=1\r\n"
                    "MTLOG ts=0.0 ev=net pci=0000:02:00.0 id=8086:10d3 rev=00 driver=intel selected=0\r\n",
                    sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    enable_tty_log = false;
    serial_bytes[0] = 0;
    serial_used = 0;
    network_used = 0;
    slog("error", " addr=0x%x expect=0x%x actual=0x%x", (uintptr_t)0x123, (uintptr_t)0x456, (uintptr_t)0x789);
    assert(!serial_bytes[0]);
    assert(!strncmp(network_bytes, "MTLOG ts=0.0 ev=error addr=0x123 expect=0x456 actual=0x789\r\n",
                    sizeof network_bytes));
}
