// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_AST_H
#define PPC64_AST_H
/**
 * \file
 *
 * Provides the display set-up for the graphics device in the ASPEED AST2500
 * BMC, which drives the onboard video output of OpenPOWER machines such as
 * the Raptor Talos II and Blackbird.
 */

#include <stdbool.h>

#define PCI_VID_ASPEED          0x1a03
#define PCI_DID_ASPEED_VGA      0x2000

/**
 * The PCI revision of the device identifies the chip generation: 0x4n is
 * the AST2500, the only one we support.
 */
#define AST_REVISION_MASK       0xf0
#define AST_REVISION_AST2500    0x40

/**
 * Puts the device with the given index in the PCI device list into a
 * 1024x768 graphics mode, and records its frame buffer in the boot
 * parameters. Returns false if the device can't be used.
 */
bool ast_init(int device);

#endif // PPC64_AST_H
