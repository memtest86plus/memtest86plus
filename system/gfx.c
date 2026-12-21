// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester

#include <stdbool.h>
#include <stdint.h>

#include "font.h"
#include "font_scale.h"
#include "screen.h"

#include "gfx.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define MAX_GLYPH_POINTS    127

#define SUB_SCANLINES       16      // samples per pixel row (a divisor of 256)
#define CURVE_STEPS         8       // lines per curve (the curve code relies on this value)

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static screen_fb_t fb;

// The coverage of the pixels of one row of a vector image, as signed differences
// between neighbours, and the row it applies to.
static int16_t row_cover[GFX_MAX_VECTOR_WIDTH + 2];
static int row_num;
static int row_width;

// The points of one contour, in 24.8 fixed-point pixels, followed by a copy of the first one.
static int contour[MAX_GLYPH_POINTS + 1][2];

static font_scale_t text_scale;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static uint32_t pack(uint32_t colour)
{
    return ((colour >> 16) & 0xff) << fb.red_pos
         | ((colour >>  8) & 0xff) << fb.green_pos
         | ((colour >>  0) & 0xff) << fb.blue_pos;
}

static void put_pixel(int x, int y, uint32_t pixel)
{
    if (x < 0 || y < 0 || x >= fb.width || y >= fb.height) return;

    ((uint32_t *)fb.base)[y * fb.stride + x] = pixel;
}

// Adds an edge of an outline to the coverage of the current row: each sample line that
// the edge crosses is covered from the crossing to the right, with the sign of the direction
// of the edge, so the edges of a closed outline cancel out everywhere but inside it.
static void add_edge(int x0, int y0, int x1, int y1)
{
    int dir = 1;
    if (y0 > y1) {
        int t;
        t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dir = -1;
    }
    int top = row_num << 8;
    for (int y = top + 128 / SUB_SCANLINES; y < top + 256; y += 256 / SUB_SCANLINES) {
        if (y < y0 || y >= y1) continue;

        int x = x0 + (int64_t)(x1 - x0) * (y - y0) / (y1 - y0);
        if (x < 0) x = 0;
        if (x > row_width << 8) x = row_width << 8;
        int frac = x & 0xff;
        row_cover[(x >> 8)]     += dir * (256 - frac);
        row_cover[(x >> 8) + 1] += dir * frac;
    }
}

// Adds a quadratic Bezier curve from a to b with control point c, as CURVE_STEPS edges.
static void add_curve(const int *a, const int *c, const int *b)
{
    // Forward differences, in 1/64 units: 64 * B(j/8) = 64a + 16j(c - a) + j*j(a - 2c + b).
    int point[2], delta[2], delta2[2], from[2];
    for (int i = 0; i < 2; i++) {
        delta2[i] = a[i] - 2 * c[i] + b[i];
        delta[i]  = 16 * (c[i] - a[i]) + delta2[i];
        point[i]  = 64 * a[i];
        from[i]   = a[i];
    }
    for (int step = 0; step < CURVE_STEPS; step++) {
        int to[2];
        for (int i = 0; i < 2; i++) {
            point[i] += delta[i];
            delta[i] += 2 * delta2[i];
            to[i] = point[i] >> 6;
        }
        add_edge(from[0], from[1], to[0], to[1]);
        from[0] = to[0];
        from[1] = to[1];
    }
}

// Adds the outline of a glyph, with its origin at (x,y) image units, to the coverage of the
// current row. scale is the number of pixels per image unit in 16.16 fixed point.
static void add_glyph(const uint8_t *data, int number, int x, int y, int scale)
{
    for (;;) {
        int num_points = *data++;
        if (num_points == 0) {
            if (number-- == 0) return;
            continue;
        }
        const uint8_t *flags = data;
        data += (num_points + 7) / 8;
        if (number != 0) {
            data += 2 * num_points;
            continue;
        }

        int px = x;
        int py = y;
        for (int i = 0; i < num_points; i++) {
            px += (int8_t)*data++;
            py += (int8_t)*data++;
            if (i == 0) {
                x = px;
                y = py;
            }
            contour[i][0] = (px * scale) >> 8;
            contour[i][1] = (py * scale) >> 8;
        }
        contour[num_points][0] = contour[0][0];
        contour[num_points][1] = contour[0][1];

        for (int i = 1; i <= num_points; i++) {
            const int *from = contour[i - 1];
            if (i < num_points && ((flags[i / 8] >> (i % 8)) & 1)) {
                add_curve(from, contour[i], contour[i + 1]);
                i++;
            } else {
                add_edge(from[0], from[1], contour[i][0], contour[i][1]);
            }
        }
    }
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void gfx_init(const screen_fb_t *info)
{
    fb = *info;
}

void gfx_fill_rect(int x, int y, int width, int height, uint32_t colour)
{
    if (x < 0) { width  += x; x = 0; }
    if (y < 0) { height += y; y = 0; }
    if (x + width  > fb.width)  width  = fb.width  - x;
    if (y + height > fb.height) height = fb.height - y;

    uint32_t pixel = pack(colour);
    for (int row = y; row < y + height; row++) {
        uint32_t *line = (uint32_t *)fb.base + row * fb.stride;
        for (int col = x; col < x + width; col++) {
            line[col] = pixel;
        }
    }
}

void gfx_draw_text(int x, int y, int scale, uint32_t colour, const char *str)
{
    if (scale > FONT_MAX_SCALE) scale = FONT_MAX_SCALE;

    int width  = FONT_WIDTH  * scale;
    int height = FONT_HEIGHT * scale;
    font_scale_init(&text_scale, width, height);

    uint32_t pixel = pack(colour);
    for (; *str != '\0'; str++, x += width) {
        uint8_t ch = *str;
        for (int py = 0; py < height; py++) {
            uint8_t  font_row = font_data[ch][text_scale.font_y[py]];
            uint32_t steps    = font_row_steps(ch, text_scale.font_y[py]);
            for (int px = 0; px < width; px++) {
                int coverage = font_scale_coverage(&text_scale, font_row, steps, px, py);
                if (coverage == FONT_FULL_COVERAGE) {
                    put_pixel(x + px, y + py, pixel);
                } else if (coverage != 0) {
                    // Text is only drawn on black: a partly covered pixel is a darker shade.
                    uint32_t shade = 0;
                    for (int shift = 0; shift < 24; shift += 8) {
                        shade |= (((colour >> shift) & 0xff) * coverage / FONT_FULL_COVERAGE) << shift;
                    }
                    put_pixel(x + px, y + py, pack(shade));
                }
            }
        }
    }
}

void gfx_draw_vector(int x, int y, int width, const gfx_vector_t *image, bool rotated)
{
    if (width > GFX_MAX_VECTOR_WIDTH) width = GFX_MAX_VECTOR_WIDTH;

    int scale  = (width << 16) / image->width;
    int height = gfx_vector_height(width, image);

    row_width = width;

    // Each row is drawn in one go, without reading the framebuffer back: the outlines
    // of a run are walked once per row.
    const uint16_t *place = image->places;
    for (int i = 0; i < image->num_runs; i++) {
        const gfx_run_t *run = &image->runs[i];
        for (row_num = 0; row_num < height; row_num++) {
            int glyph_x = run->x;
            for (int j = 0; j < run->count; j++) {
                glyph_x += place[j] & 0x7ff;
                add_glyph(image->glyphs, place[j] >> 11, glyph_x, run->y, scale);
            }
            int sum = 0;
            for (int col = 0; col < width; col++) {
                sum += row_cover[col];
                row_cover[col] = 0;
                int coverage = (sum < 0 ? -sum : sum) / SUB_SCANLINES;
                if (coverage == 0) continue;
                if (coverage > 256) coverage = 256;
                // The image is only drawn on black: a partly covered pixel is a darker shade.
                uint32_t shade = ((((run->colour & 0xff00ff) * coverage) >> 8) & 0xff00ff)
                               | ((((run->colour & 0x00ff00) * coverage) >> 8) & 0x00ff00);
                if (rotated) {
                    put_pixel(x + row_num, y + width - 1 - col, pack(shade));
                } else {
                    put_pixel(x + col, y + row_num, pack(shade));
                }
            }
            row_cover[width] = 0;
            row_cover[width + 1] = 0;
        }
        place += run->count;
    }
}
