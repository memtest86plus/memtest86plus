// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "../../system/terminal.h"
#include "../../system/screen.h"
#include "console.h"
#include "udp.h"
#include <string.h>
#include <stdio.h>
vga_buffer_t shadow_buffer;
static uint64_t now;
static unsigned datagrams;
static uint8_t rows[1024];
static bool blocked;
uint64_t net_now(void)
{
    return now;
}
bool net_udp_frame_begin(net_interface_t *n, net_udp_frame_t *frame)
{
    (void)n;
    (void)frame;
    return !blocked;
}
bool net_udp_frame_send(net_interface_t *n, net_udp_frame_t *frame, size_t length)
{
    (void)n;
    const char *s = (const char *)frame->packet.bytes + NET_UDP_PAYLOAD_OFFSET;
    assert(length <= NET_PAYLOAD_MAX && s[0] == '\x1b' && s[1] == '[');
    assert(s[length - 1] != '\x1b');
    /* Decode the ANSI row from the leading "\x1b[<row>;<col>H". */
    unsigned row = 0;
    size_t i = 2;
    while (i < length && s[i] >= '0' && s[i] <= '9') {
        row = row * 10 + (unsigned)(s[i++] - '0');
    }
    assert(i < length && s[i] == ';' && row && row <= SCREEN_HEIGHT);
    if (datagrams < sizeof rows) {
        rows[datagrams] = (uint8_t)(row - 1);
    }
    datagrams++;
    return true;
}
typedef struct {
    uint64_t pad;
    net_udp_frame_t frame;
} test_scratch_t;
static test_scratch_t scratch;

int main(void)
{
    char out[512];
    assert(terminal_position(out, sizeof out, 24, 79) == 8);
    assert(!memcmp(out, "\x1b[25;80H", 8));
    assert(!strcmp(terminal_inverse(true), "\x1b[7m"));
    assert(terminal_character(0xb3) == '|' && terminal_character(0xc4) == '-' && terminal_character(1) == '?');
    for (int row = 0; row < 25; row++) {
        for (int col = 0; col < 80; col++) {
            shadow_buffer[row][col] = (vga_char_t){.ch = 'A', .attr = (col % 2) ? 0x17 : 0x4f};
        }
    }
    int next;
    size_t length = terminal_encode_span(out, 32, 1, 0, 79, &next);
    assert(length <= 32 && next > 0 && next < 80 && out[length - 1] == 'A');
    net_interface_t n = {0};
    n.arena.cpu = (uintptr_t)&scratch;
    n.arena.size = sizeof scratch;
    n.frame_offset = (uint32_t)((uintptr_t)&scratch.frame - (uintptr_t)&scratch);
    blocked = true;
    net_console_service(&n, now);
    assert(!datagrams);
    n.link_up = true;
    blocked = false;
    for (unsigned i = 0; i < 1000; i++) {
        net_console_service(&n, now);
    }
    assert(datagrams >= 50);
    unsigned before = datagrams;
    for (unsigned i = 0; i < 10; i++) {
        net_console_service(&n, now);
    }
    assert(datagrams == before);
    net_console_dirty(&n, 3, 10, 3, 11);
    net_console_service(&n, now);
    assert(datagrams == before + 1);

    /* Rows are sent round-robin so a continuously redrawn top row cannot
     * keep the lower rows from being sent. */
    for (int row = 0; row < SCREEN_HEIGHT; row++) {
        __atomic_store_n(&n.dirty[row], 0, __ATOMIC_RELAXED);
    }
    n.dirty_row = 0;
    n.redraw_deadline = 1000000;
    for (int row = 0; row < 6; row++) {
        net_console_dirty(&n, row, 10, row, 11);
    }
    unsigned base = datagrams;
    net_console_service(&n, now);
    assert(datagrams == base + 4);
    assert(rows[base] == 0 && rows[base + 1] == 1 && rows[base + 2] == 2 && rows[base + 3] == 3);
    /* Re-dirtying row 0 must not make the next pass restart there. */
    net_console_dirty(&n, 0, 10, 0, 11);
    net_console_service(&n, now);
    assert(datagrams == base + 7);
    assert(rows[base + 4] == 4 && rows[base + 5] == 5 && rows[base + 6] == 0);
    n.redraw_deadline = 10000;
    now = 10000;
    for (unsigned i = 0; i < 100; i++) {
        net_console_service(&n, now);
    }
    assert(datagrams > before + 1);
    n.link_up = false;
    unsigned down = datagrams;
    net_console_service(&n, now);
    assert(datagrams == down);
    puts("Terminal: serial positioning/conversion, complete ANSI boundaries, dirty spans and periodic loss recovery "
         "passed");
}
