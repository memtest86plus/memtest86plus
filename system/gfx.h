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
#define GFX_MAX_VECTOR_WIDTH    1280

/**
 * A run of a vector image: a row of glyphs filled with one colour, starting at
 * (x,y) image units.
 */
typedef struct {
    uint32_t        colour;
    uint16_t        x;
    uint16_t        y;
    uint16_t        count;
} gfx_run_t;

/**
 * A vector image, drawn at any width: a list of runs of glyphs, the glyphs being
 * filled outlines made of straight lines and quadratic Bezier curves. Sizes and
 * positions are in image units.
 *
 * places has one entry per glyph of each run in turn: the glyph number in bits
 * 15:11 and the distance from the origin of the previous glyph of the run (from
 * the run origin for the first one) in bits 10:0.
 *
 * glyphs is a stream of contours. Each contour starts with its number of points n
 * (at most 127), followed by (n + 7) / 8 bytes of flags (bit i set if point i is
 * the control point of a curve that ends at the next point, the other points being
 * joined by lines), then by n pairs of signed bytes (dx, dy), each point relative
 * to the previous one. The first point of a contour is relative to the first point
 * of the previous contour (to the glyph origin for the first one), and a contour
 * closes back on its first point. A zero byte ends the glyph.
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
 * Returns the height in pixels of the vector image when drawn at the specified
 * width.
 */
static inline int gfx_vector_height(int width, const gfx_vector_t *image)
{
    return (width * image->height + image->width - 1) / image->width;
}

/**
 * Draws the vector image at (x,y) (top left), scaled to the specified width in
 * pixels (at most GFX_MAX_VECTOR_WIDTH), blended over black. Not reentrant.
 * If rotated, it is turned 90 degrees counter-clockwise (read bottom to top).
 */
void gfx_draw_vector(int x, int y, int width, const gfx_vector_t *image, bool rotated);

#endif // GFX_H
