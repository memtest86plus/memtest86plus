// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <assert.h>
#include <string.h>
#include "../../app/reports.c"

uint32_t clks_per_msec;
bool enable_tty_log;
bool enable_net_log;
static char serial_bytes[512], network_bytes[512];
void net_log_record(const char *record, size_t size)
{
    memcpy(network_bytes, record, size);
    network_bytes[size] = 0;
}
void tty_send_string(const char *record)
{
    memcpy(serial_bytes, record, strlen(record) + 1);
}
int main(void)
{
    enable_tty_log = true;
    enable_net_log = true;
    slog("test_end", " test=%i errors=%i", 3, 7);
    assert(!strncmp(serial_bytes, "MTLOG ts=0.0 ev=test_end test=3 errors=7\r\n", sizeof serial_bytes));
    assert(!strncmp(serial_bytes, network_bytes, sizeof serial_bytes));
    enable_tty_log = false;
    serial_bytes[0] = 0;
    slog("error", " addr=0x%x expect=0x%x actual=0x%x", (uintptr_t)0x123, (uintptr_t)0x456, (uintptr_t)0x789);
    assert(!serial_bytes[0]);
    assert(!strncmp(network_bytes, "MTLOG ts=0.0 ev=error addr=0x123 expect=0x456 actual=0x789\r\n",
                    sizeof network_bytes));
}
