// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester

#include <stdbool.h>
#include <stdint.h>

#include "font.h"

#include "font_scale.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define SUBSAMPLES  4       // per destination pixel, in each direction

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

uint32_t font_steps[FONT_SLOPE_CHARS][FONT_HEIGHT];

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static bool steps_found = false;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// Returns a row of the font with two blank pixels on each side (pixel x is bit 9 - x).
static uint32_t font_row(uint8_t ch, int y)
{
    if (y < 0 || y >= FONT_HEIGHT) {
        return 0;
    }
    return (uint32_t)font_data[ch][y] << 2;
}

// Moves each pixel of a row n columns against direction dx: every bit then holds its neighbour in that direction.
static uint32_t beside(uint32_t row, int dx, int n)
{
    return (dx > 0) ? row << n : row >> n;
}

// Returns the pixels of a font row whose corner towards (dx, the row above) is the step of a
// staircase: one of the two edges of the corner is one pixel long and ends on a corner of the
// other kind. The slope then fills the corner of a blank pixel or cuts the corner of a set one.
// Right angles are left alone, and so is a pixel that sticks out alone (a serif).
static uint8_t step_mask(uint32_t row, uint32_t above, uint32_t above2, uint32_t below, int dx)
{
    uint32_t fill_h = ~beside(row, -dx, 1) & ~beside(above, -dx, 1) & (above2 | beside(above2, -dx, 1));
    uint32_t fill_v = ~below & ~beside(below, dx, 1) & (beside(row, dx, 2) | beside(below, dx, 2));
    uint32_t fill   = ~row & beside(row, dx, 1) & above & (~beside(above, dx, 1) | fill_h | fill_v);

    uint32_t cut_h  = beside(above, -dx, 1) & (below | beside(below, dx, 1));
    uint32_t cut_v  = beside(below, dx, 1) & (beside(row, -dx, 1) | beside(above, -dx, 1));
    uint32_t cut    = row & ~beside(row, dx, 1) & ~above & ~beside(above, dx, 1) & (cut_h | cut_v);

    return (fill | cut) >> 2;
}

// Returns the steps of font row y at its top left, top right, bottom left and bottom right corners,
// one byte each from the highest.
static uint32_t find_steps(uint8_t ch, int y)
{
    uint32_t row    = font_row(ch, y);
    uint32_t above  = font_row(ch, y - 1);
    uint32_t above2 = font_row(ch, y - 2);
    uint32_t below  = font_row(ch, y + 1);
    uint32_t below2 = font_row(ch, y + 2);
    return (uint32_t)step_mask(row, above, above2, below, -1) << 24
         | (uint32_t)step_mask(row, above, above2, below,  1) << 16
         | (uint32_t)step_mask(row, below, below2, above, -1) << 8
         | (uint32_t)step_mask(row, below, below2, above,  1);
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void font_scale_init(font_scale_t *scale, int width, int height)
{
    if (!steps_found) {
        for (int ch = 0; ch < FONT_SLOPE_CHARS; ch++) {
            for (int y = 0; y < FONT_HEIGHT; y++) {
                font_steps[ch][y] = find_steps(ch, y);
            }
        }
        steps_found = true;
    }

    for (int x = 0; x < width; x++) {
        scale->font_x[x] = (x * FONT_WIDTH) / width;
    }
    for (int y = 0; y < height; y++) {
        scale->font_y[y] = (y * FONT_HEIGHT) / height;
    }
    for (int x = 0; x <= FONT_WIDTH; x++) {
        scale->x_start[x] = (x * width + FONT_WIDTH - 1) / FONT_WIDTH;
    }
    for (int y = 0; y <= FONT_HEIGHT; y++) {
        scale->y_start[y] = (y * height + FONT_HEIGHT - 1) / FONT_HEIGHT;
    }

    // The slope cuts half of each edge. No slopes at the font size.
    bool enlarged = (width != FONT_WIDTH || height != FONT_HEIGHT);
    for (int k = 0; k < 4; k++) {
        int w = width  / FONT_WIDTH  + k % 2;
        int h = height / FONT_HEIGHT + k / 2;
        for (int y = 0; y < FONT_MAX_SCALE; y++) {
            for (int x = 0; x < FONT_MAX_SCALE; x++) {
                int count = 0;
                for (int i = 0; i < SUBSAMPLES * SUBSAMPLES && enlarged && x < w && y < h; i++) {
                    int u = 2 * (x * SUBSAMPLES + i % SUBSAMPLES) + 1;      // over 2 * w * SUBSAMPLES
                    int v = 2 * (y * SUBSAMPLES + i / SUBSAMPLES) + 1;      // over 2 * h * SUBSAMPLES
                    if (u * h + v * w < w * h * SUBSAMPLES) {
                        count++;
                    }
                }
                scale->slope[k / 2][k % 2][y][x] = count;
            }
        }
    }
}
