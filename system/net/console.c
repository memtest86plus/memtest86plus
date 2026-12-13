// SPDX-License-Identifier: GPL-2.0-only

#include "console.h"
#include "udp.h"
#include "time.h"
#include "../terminal.h"
#include "../screen.h"

_Static_assert(NET_DIRTY_ROWS >= SCREEN_HEIGHT, "dirty map covers the screen");
_Static_assert(NET_DIRTY_BLOCKS * NET_DIRTY_BLOCK_SIZE >= SCREEN_WIDTH, "dirty blocks cover a row");
_Static_assert(NET_DIRTY_BLOCKS <= 8, "dirty mask fits in uint8_t");
_Static_assert(NET_PAYLOAD_MAX >= 32, "console encode capacity");

static void mark_row(net_interface_t *n, int row, uint8_t mask)
{
    __atomic_fetch_or(&n->dirty[row], mask, __ATOMIC_RELAXED);
}

static void rearm_rows(net_interface_t *n, int first_row, int last_row)
{
    for (int row = first_row; row <= last_row; row++) {
        mark_row(n, row, (1u << NET_DIRTY_BLOCKS) - 1);
    }
}

void net_console_dirty(net_interface_t *n, int first_row, int first_col, int last_row, int last_col)
{
    if (!n) {
        return;
    }
    if (first_row < 0) {
        first_row = 0;
    }
    if (first_col < 0) {
        first_col = 0;
    }
    if (last_row >= SCREEN_HEIGHT) {
        last_row = SCREEN_HEIGHT - 1;
    }
    if (last_col >= SCREEN_WIDTH) {
        last_col = SCREEN_WIDTH - 1;
    }
    if (first_row > last_row || first_col > last_col) {
        return;
    }
    unsigned first_block = first_col / NET_DIRTY_BLOCK_SIZE;
    unsigned last_block = last_col / NET_DIRTY_BLOCK_SIZE;
    uint8_t mask = (uint8_t)((1u << (last_block + 1)) - (1u << first_block));
    for (int row = first_row; row <= last_row; row++) {
        mark_row(n, row, mask);
    }
}

static bool send_span(net_interface_t *n, int row, int first, int last, int *resume)
{
    if (row < 0 || row >= SCREEN_HEIGHT || first < 0 || last >= SCREEN_WIDTH ||
        first > last) {
        return true;
    }
    net_udp_frame_t *frame = net_interface_udp_frame(n);
    if (!frame) {
        *resume = first;
        return false;
    }
    int next;
    /* Encode before beginning the frame so an invalid or empty span cannot
     * resolve ARP or update counters through net_udp_frame_begin(). */
    size_t length = terminal_encode_span((char *)frame->packet + NET_UDP_PAYLOAD_OFFSET,
                                         NET_PAYLOAD_MAX, row, first, last, &next);
    if (!length) {
        /* Invalid or empty span: clear it instead of retrying forever. */
        return true;
    }
    if (!net_udp_frame_begin(n, frame)) {
        *resume = first;
        return false;
    }
    if (!net_udp_frame_send(n, frame, length)) {
        *resume = first;
        return false;
    }
    if (next <= last) {
        *resume = next;
        return false;
    }
    return true;
}

bool net_console_pending(net_interface_t *n)
{
    for (unsigned row = 0; row < NET_DIRTY_ROWS; row++) {
        if (__atomic_load_n(&n->dirty[row], __ATOMIC_RELAXED)) {
            return true;
        }
    }
    return false;
}

void net_console_service(net_interface_t *n, uint64_t now)
{
    if (net_interface_tx_gated(n, now)) {
        return;
    }
    bool redraw = net_expired(now, n->redraw_deadline);
    if (redraw) {
        rearm_rows(n, 0, SCREEN_HEIGHT - 1);
        n->redraw_deadline = net_deadline(now, NET_CONSOLE_REDRAW_MS);
    }
    /* A full redraw is a bounded catch-up; send more rows per pass. */
    unsigned budget = redraw ? NET_CONSOLE_BUDGET_CATCHUP : NET_CONSOLE_BUDGET;
    for (unsigned batch = 0; batch < budget; batch++) {
        int row = n->dirty_row;
        uint8_t mask = 0;
        bool found = false;
        /* Resume after the row sent last time, so a row that is redrawn
         * continuously cannot keep the lower rows from being sent. */
        for (unsigned step = 0; step < NET_DIRTY_ROWS; step++) {
            mask = __atomic_exchange_n(&n->dirty[row], 0, __ATOMIC_ACQ_REL);
            if (mask) {
                found = true;
                break;
            }
            if (++row == NET_DIRTY_ROWS) {
                row = 0;
            }
        }
        if (!found) {
            return;
        }
        /* mask holds the dirty blocks for this row; send each contiguous
         * run as one ANSI span. */
        for (unsigned block = 0; block < NET_DIRTY_BLOCKS;) {
            if (!(mask & (1u << block))) {
                block++;
                continue;
            }
            unsigned first_block = block;
            while (block < NET_DIRTY_BLOCKS && (mask & (1u << block))) {
                block++;
            }
            int first = first_block * NET_DIRTY_BLOCK_SIZE;
            int last = block * NET_DIRTY_BLOCK_SIZE - 1;
            if (last >= SCREEN_WIDTH) {
                last = SCREEN_WIDTH - 1;
            }
            int resume;
            if (!send_span(n, row, first, last, &resume)) {
                /* Re-mark the unsent part of this span and every originally
                 * dirty block after it; earlier blocks were sent successfully. */
                unsigned resume_block = (unsigned)resume / NET_DIRTY_BLOCK_SIZE;
                uint8_t span = (uint8_t)(((1u << block) - 1) & ~((1u << resume_block) - 1));
                uint8_t remaining = mask & (uint8_t)~((1u << block) - 1);
                mark_row(n, row, span | remaining);
                return;
            }
        }
        n->dirty_row = (uint8_t)(row + 1 == NET_DIRTY_ROWS ? 0 : row + 1);
    }
}
