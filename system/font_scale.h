// SPDX-License-Identifier: GPL-2.0
#ifndef FONT_SCALE_H
#define FONT_SCALE_H
/**
 * \file
 *
 * Provides the enlargement of the font for the native graphics mode. Each font
 * pixel covers a whole number of destination pixels, and the steps of the
 * staircases are replaced by anti-aliased slopes.
 *
 *//*
 * Copyright (C) 2026 Sam Demeulemeester.
 */

#include <stdint.h>

#include "font.h"

/**
 * The largest enlargement factor.
 */
#define FONT_MAX_SCALE      5

/**
 * The coverage of a destination pixel that lies fully inside a glyph.
 */
#define FONT_FULL_COVERAGE  16

/**
 * The characters that get slopes (ASCII). The others are enlarged as they are.
 */
#define FONT_SLOPE_CHARS    128

/**
 * The geometry of an enlarged character cell.
 */
typedef struct {
    uint8_t     font_x[FONT_WIDTH  * FONT_MAX_SCALE];   // font column of each destination column
    uint8_t     font_y[FONT_HEIGHT * FONT_MAX_SCALE];   // font row of each destination row
    uint8_t     x_start[FONT_WIDTH  + 1];               // first destination column of each font column
    uint8_t     y_start[FONT_HEIGHT + 1];               // first destination row of each font row
    // Coverage of the slope at the top left corner of a font pixel, for each of its
    // destination pixels and for the two sizes it can have in each direction.
    uint8_t     slope[2][2][FONT_MAX_SCALE][FONT_MAX_SCALE];
} font_scale_t;

/**
 * The pixels of each font row that have a slope at their top left, top right,
 * bottom left and bottom right corner: one byte each, from the highest.
 */
extern uint32_t font_steps[FONT_SLOPE_CHARS][FONT_HEIGHT];

/**
 * Prepares the enlargement of the font to a width x height character cell,
 * at most FONT_MAX_SCALE times the font size.
 */
void font_scale_init(font_scale_t *scale, int width, int height);

/**
 * Returns the steps of a row of character ch, 0 if it is enlarged as it is.
 */
static inline uint32_t font_row_steps(uint8_t ch, int font_y)
{
    return (ch < FONT_SLOPE_CHARS) ? font_steps[ch][font_y] : 0;
}

/**
 * Returns the coverage (0 to FONT_FULL_COVERAGE) of pixel (x,y) of an enlarged
 * character, given the pixels and the steps of font row font_y[y].
 */
static inline int font_scale_coverage(const font_scale_t *scale, uint8_t font_row, uint32_t steps, int x, int y)
{
    int font_x = scale->font_x[x];
    int font_y = scale->font_y[y];
    int full = ((font_row << font_x) & 0x80) ? FONT_FULL_COVERAGE : 0;

    steps &= 0x80808080 >> font_x;
    if (steps == 0) {
        return full;
    }
    int w = scale->x_start[font_x + 1] - scale->x_start[font_x];
    int h = scale->y_start[font_y + 1] - scale->y_start[font_y];
    const uint8_t (*slope)[FONT_MAX_SCALE] = scale->slope[h - scale->y_start[FONT_HEIGHT] / FONT_HEIGHT]
                                                         [w - scale->x_start[FONT_WIDTH]  / FONT_WIDTH];
    int left   = x - scale->x_start[font_x];
    int top    = y - scale->y_start[font_y];
    int right  = w - 1 - left;
    int bottom = h - 1 - top;

    int count = 0;
    if (steps & 0xff000000) count += slope[top][left];
    if (steps & 0x00ff0000) count += slope[top][right];
    if (steps & 0x0000ff00) count += slope[bottom][left];
    if (steps & 0x000000ff) count += slope[bottom][right];
    return full ? FONT_FULL_COVERAGE - count : count;
}

#endif // FONT_SCALE_H
