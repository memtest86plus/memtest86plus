// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include <stdio.h>
#include "../../system/screen.c"
static unsigned notifications;
static uint8_t expected;
static void draw(int row, int col, uint8_t ch, uint8_t attr)
{
    shadow_buffer[row][col] = (vga_char_t){.ch = ch, .attr = attr};
}
void net_screen_dirty(int first_row, int first_col, int last_row, int last_col)
{
    // Emulate another CPU consuming the notification immediately.
    for (int row = first_row; row <= last_row; row++) {
        for (int col = first_col; col <= last_col; col++) {
            assert(shadow_buffer[row][col].ch == expected);
        }
    }
    notifications++;
}
int main(void)
{
    put_char_raw = draw;
    expected = 'x';
    print_char(1, 2, 'x');
    assert(notifications == 1);
    expected = 'y';
    put_value(1, 2, 0x1f79);
    assert(notifications == 2);
    expected = ' ';
    clear_screen();
    assert(notifications == 2002);
    expected = 'z';
    draw(2, 2, 'z', 0x07);
    draw(2, 3, 'z', 0x07);
    uint16_t saved[2];
    save_screen_region(2, 2, 2, 3, saved);
    expected = ' ';
    clear_screen_region(2, 2, 2, 3);
    assert(notifications == 2004);
    expected = 'z';
    restore_screen_region(2, 2, 2, 3, saved);
    assert(notifications == 2006);
    expected = ' ';
    clear_screen_region(-10, -10, SCREEN_HEIGHT + 5, SCREEN_WIDTH + 5);
    assert(notifications == 4006);
    scroll_screen_region(0, 0, 3, 4);
    assert(notifications == 4026);
    print_char(-1, 0, 'x');
    clear_screen_region(5, 0, 2, 0);
    assert(notifications == 4026);
    puts("Screen: dirty notifications follow every completed character write");
}
