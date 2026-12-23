// SPDX-License-Identifier: GPL-2.0
#ifndef GFX_H
#define GFX_H
/**
 * \file
 *
 * Provides write-only drawing primitives for a native-mode 32bpp framebuffer
 * Colours are specified as 0xRRGGBB values.
 *
 *//*
 * Copyright (C) 2026 Sam Demeulemeester.
 */

#include <stdbool.h>
#include <stdint.h>

#include "screen.h"

/**
 * The largest width, in pixels, at which a vector image can be drawn.
 */
#define GFX_MAX_VECTOR_WIDTH    800

/**
 * A run of a vector image: glyphs in one colour, from (x,y) in image units.
 */
typedef struct {
    uint32_t        colour;
    uint16_t        x;
    uint16_t        y;
    uint16_t        count;
} gfx_run_t;

/**
 * A vector image: runs of glyphs, which are filled outlines made of lines and
 * quadratic Bezier curves. Sizes and positions are in image units.
 *
 * places: one entry per glyph, its number in bits 15:11 and the distance from
 * the previous origin (first the run's) in bits 10:0.
 *
 * glyphs: contours, each a point count n (1 to 127), (n + 7) / 8 flag bytes
 * (bit i: point i is a curve control point) and n signed (dx, dy) steps, the
 * first one from the start of the previous contour. A zero byte ends a glyph.
 */
typedef struct {
    uint16_t        width;
    uint16_t        height;
    int             num_runs;
    const gfx_run_t *runs;
    const uint16_t  *places;
    const uint8_t   *glyphs;
} gfx_vector_t;

/**
 * Initialises the drawing primitives for the specified framebuffer.
 */
void gfx_init(const screen_fb_t *fb);

/**
 * Fills the specified rectangle with the specified colour.
 */
void gfx_fill_rect(int x, int y, int width, int height, uint32_t colour);

/**
 * Draws the string at (x,y) (top left) on a black background, using the
 * 8x16 font enlarged by an integer scale factor. Not reentrant.
 */
void gfx_draw_text(int x, int y, int scale, uint32_t colour, const char *str);

/**
 * Returns the height in pixels of the vector image drawn at this width.
 */
static inline int gfx_vector_height(int width, const gfx_vector_t *image)
{
    return (width * image->height + image->width - 1) / image->width;
}

/**
 * Draws the vector image over black at (x,y) (top left), scaled to the given
 * width. If rotated, it reads bottom to top. Not reentrant.
 */
void gfx_draw_vector(int x, int y, int width, const gfx_vector_t *image, bool rotated);

#endif // GFX_H
