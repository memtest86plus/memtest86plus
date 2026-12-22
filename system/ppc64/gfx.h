// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_GFX_H
#define PPC64_GFX_H
/**
 * \file
 *
 * Provides the display set-up for OpenPOWER machines. Nothing hands us a
 * working display on these machines, so we have to find a graphics device we
 * know how to drive and put it into a graphics mode ourselves.
 */

/**
 * The mode we set: big enough for our 80x25 text screen with an 8x16 font,
 * and supported by any monitor.
 */
#define MODE_WIDTH              1024
#define MODE_HEIGHT             768
#define MODE_DEPTH              32
#define MODE_STRIDE             (MODE_WIDTH * (MODE_DEPTH / 8))

/**
 * Looks for a supported graphics device and, if one is found, sets it up
 * and describes its frame buffer in the boot parameters. Called by the
 * startup code on the boot CPU, after address translation has been enabled.
 * Only the first call does anything.
 */
void gfx_init(void);

#endif // PPC64_GFX_H
