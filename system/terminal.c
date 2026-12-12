// SPDX-License-Identifier: GPL-2.0-only
#include "terminal.h"
#include "screen.h"
#include "../lib/string.h"

static size_t decimal(char *out, unsigned value)
{
    size_t n = 0;
    if (value >= 10) {
        out[n++] = '0' + value / 10;
    }
    out[n++] = '0' + value % 10;
    return n;
}
size_t terminal_position(char *out, size_t capacity, int row, int col)
{
    if (capacity < 10 || row < 0 || row >= SCREEN_HEIGHT || col < 0 || col >= SCREEN_WIDTH) {
        return 0;
    }
    size_t n = 0;
    out[n++] = '\x1b';
    out[n++] = '[';
    n += decimal(out + n, row + 1);
    out[n++] = ';';
    n += decimal(out + n, col + 1);
    out[n++] = 'H';
    return n;
}
uint8_t terminal_character(uint8_t ch)
{
    if (ch >= 32 && ch <= 127) {
        return ch;
    }
    switch (ch) {
    case 0xb3:
        return '|';
    case 0xc1:
    case 0xc2:
    case 0xc4:
        return '-';
    case 0xf8:
        return '*';
    default:
        return '?';
    }
}
const char *terminal_inverse(bool inverse)
{
    return inverse ? "\x1b[7m" : "\x1b[0m";
}
static size_t attributes(char *out, uint8_t attr)
{
    static const uint8_t ansi[] = {0, 4, 2, 6, 1, 5, 3, 7};
    size_t n = 0;
    out[n++] = '\x1b';
    out[n++] = '[';
    out[n++] = '0';
    out[n++] = ';';
    n += decimal(out + n, (attr & 8 ? 90 : 30) + ansi[attr & 7]);
    out[n++] = ';';
    n += decimal(out + n, 40 + ansi[(attr >> 4) & 7]);
    out[n++] = 'm';
    return n;
}
size_t terminal_encode_span(char *out, size_t capacity, int row, int first, int last, int *next)
{
    *next = first;
    if (row < 0 || row >= SCREEN_HEIGHT || first < 0 || last >= SCREEN_WIDTH || first > last || capacity < 32) {
        return 0;
    }
    size_t length = terminal_position(out, capacity, row, first);
    int previous = -1;
    for (int col = first; col <= last; col++) {
        uint16_t value = __atomic_load_n(&shadow_buffer[row][col].value, __ATOMIC_RELAXED);
        uint8_t ch = value & 0xff;
        uint8_t attr = value >> 8;
        char style[16];
        size_t n = attr == previous ? 0 : attributes(style, attr);
        if (n + 1 > capacity - length) {
            break;
        }
        if (n) {
            memcpy(out + length, style, n);
            length += n;
        }
        out[length++] = terminal_character(ch);
        previous = attr;
        *next = col + 1;
    }
    return length;
}
