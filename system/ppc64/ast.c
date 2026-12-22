// SPDX-License-Identifier: GPL-2.0
//
// Display set-up for the ASPEED AST2500 graphics device. See ast.h.
//
// The register sequence and the mode tables are taken from the Linux ast
// DRM driver (drivers/gpu/drm/ast), reduced to the one chip generation and
// the one mode we use. That driver carries the following notices:
//
// Copyright 2012 Red Hat Inc.
// Parts based on xf86-video-ast
// Copyright (c) 2005 ASPEED Technology Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a
// copy of this software and associated documentation files (the
// "Software"), to deal in the Software without restriction, including
// without limitation the rights to use, copy, modify, merge, publish,
// distribute, sub license, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to
// the following conditions:
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. IN NO EVENT SHALL
// THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
// OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
// USE OR OTHER DEALINGS IN THE SOFTWARE.
//
// The above copyright notice and this permission notice (including the
// next paragraph) shall be included in all copies or substantial portions
// of the Software.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fdtsetup.h"
#include "pcidev.h"
#include "vmem.h"

#include "ast.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define PCI_BAR0_REG            0x10    // the frame buffer
#define PCI_BAR1_REG            0x14    // the registers

// The VGA ports appear in the register region at this offset, less 0x380.

#define AST_IO_OFFSET           0x380
#define AST_REGS_SIZE           0x1000

#define AST_IO_AR_PORT_WRITE    0x40
#define AST_IO_MISC_PORT_WRITE  0x42
#define AST_IO_VGA_ENABLE_PORT  0x43
#define AST_IO_SEQ_PORT         0x44
#define AST_IO_DAC_INDEX_WRITE  0x48
#define AST_IO_DAC_DATA         0x49
#define AST_IO_MISC_PORT_READ   0x4c
#define AST_IO_GR_PORT          0x4e
#define AST_IO_CRTC_PORT        0x54
#define AST_IO_INPUT_STATUS1    0x5a

// The field of scratch register 0xd1 that says what kind of video transmitter
// the board has, and its value for a digital video transmitter on the chip's
// digital video output. The register's other bits say other things.

#define AST_TX_TYPE_MASK        0x0e
#define AST_TX_TYPE_DVO         0x04

// The 1024x768 60Hz mode, as the horizontal and vertical total, displayed
// size, front porch and sync width. Both sync signals are negative.

#define MODE_WIDTH              1024
#define MODE_HEIGHT             768
#define MODE_DEPTH              32
#define MODE_STRIDE             (MODE_WIDTH * (MODE_DEPTH / 8))

#define MODE_H_TOTAL            1344
#define MODE_H_FRONT_PORCH      24
#define MODE_H_SYNC             136
#define MODE_V_TOTAL            806
#define MODE_V_FRONT_PORCH      3
#define MODE_V_SYNC             6

#define MODE_REFRESH_INDEX      1
#define MODE_ID                 0x31
#define MODE_COLOR_INDEX        4       // true colour

// The pixel clock settings for 65MHz on the AST2500.

#define MODE_DCLK_PARAM1        0x80
#define MODE_DCLK_PARAM2        0x64
#define MODE_DCLK_PARAM3        0x00

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

// The standard VGA register values for a true colour graphics mode.

static const uint8_t std_misc    = 0x2f;

static const uint8_t std_seq[4]  = { 0x01, 0x0f, 0x00, 0x0e };

static const uint8_t std_crtc[25] = {
    0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e,
    0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xea, 0x8c, 0xdf, 0x28, 0x40, 0xe7, 0x04, 0xa3,
    0xff
};

static const uint8_t std_ar[20] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x01, 0x00, 0x00, 0x00
};

static const uint8_t std_gr[9] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f,
    0xff
};

// The values to give extended registers 0xa0 upwards when the chip hasn't
// been used since it was reset.

static const uint8_t ext_reg_defaults[] = { 0x0f, 0x04, 0x1f };

static uintptr_t io_base = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static inline uint8_t io_read(int port)
{
    return *(volatile uint8_t *)(io_base + port);
}

static inline void io_write(int port, uint8_t value)
{
    *(volatile uint8_t *)(io_base + port) = value;
}

static uint8_t get_index_reg(int port, uint8_t index)
{
    io_write(port, index);
    return io_read(port + 1);
}

static void set_index_reg(int port, uint8_t index, uint8_t value)
{
    io_write(port, index);
    io_write(port + 1, value);
}

// Sets an indexed register to its current value masked by preserve_mask,
// combined with the given value.
static void set_index_reg_mask(int port, uint8_t index, uint8_t preserve_mask, uint8_t value)
{
    set_index_reg(port, index, (get_index_reg(port, index) & preserve_mask) | value);
}

static void set_default_ext_regs(void)
{
    // Reset the scratch registers.
    for (int i = 0x81; i <= 0x9f; i++) {
        set_index_reg(AST_IO_CRTC_PORT, i, 0x00);
    }
    for (size_t i = 0; i < sizeof(ext_reg_defaults); i++) {
        set_index_reg(AST_IO_CRTC_PORT, 0xa0 + i, ext_reg_defaults[i]);
    }
    set_index_reg(AST_IO_CRTC_PORT, 0x8c, 0x01);
    set_index_reg(AST_IO_CRTC_PORT, 0xb7, 0x00);

    // Enable the RAMDAC.
    set_index_reg_mask(AST_IO_CRTC_PORT, 0xb6, 0xff, 0x24);
}

static void set_std_regs(void)
{
    io_write(AST_IO_MISC_PORT_WRITE, std_misc);

    // The sequencer, leaving the screen disable bit as it is.
    set_index_reg(AST_IO_SEQ_PORT, 0x00, 0x03);
    set_index_reg_mask(AST_IO_SEQ_PORT, 0x01, 0xdf, std_seq[0]);
    for (int i = 1; i < 4; i++) {
        set_index_reg(AST_IO_SEQ_PORT, i + 1, std_seq[i]);
    }

    // The CRT controller, except for the start address and offset. The
    // first step removes the write protection from registers 0 to 7.
    set_index_reg_mask(AST_IO_CRTC_PORT, 0x11, 0x7f, 0x00);
    for (int i = 0; i < 12; i++) {
        set_index_reg(AST_IO_CRTC_PORT, i, std_crtc[i]);
    }
    for (int i = 14; i < 19; i++) {
        set_index_reg(AST_IO_CRTC_PORT, i, std_crtc[i]);
    }
    for (int i = 20; i < 25; i++) {
        set_index_reg(AST_IO_CRTC_PORT, i, std_crtc[i]);
    }

    // The attribute controller. Reading the status port makes the next
    // write to the attribute port set its index.
    (void)io_read(AST_IO_INPUT_STATUS1);
    for (int i = 0; i < 20; i++) {
        io_write(AST_IO_AR_PORT_WRITE, i);
        io_write(AST_IO_AR_PORT_WRITE, std_ar[i]);
    }
    io_write(AST_IO_AR_PORT_WRITE, 0x14);
    io_write(AST_IO_AR_PORT_WRITE, 0x00);

    (void)io_read(AST_IO_INPUT_STATUS1);
    io_write(AST_IO_AR_PORT_WRITE, 0x20);

    // The graphics controller.
    for (int i = 0; i < 9; i++) {
        set_index_reg(AST_IO_GR_PORT, i, std_gr[i]);
    }
}

static void set_timing_regs(void)
{
    const int h_total       = MODE_H_TOTAL;
    const int h_display     = MODE_WIDTH;
    const int h_blank_start = MODE_WIDTH;
    const int h_blank_end   = MODE_H_TOTAL;
    const int h_sync_start  = MODE_WIDTH + MODE_H_FRONT_PORCH;
    const int h_sync_end    = MODE_WIDTH + MODE_H_FRONT_PORCH + MODE_H_SYNC;

    const int v_total       = MODE_V_TOTAL;
    const int v_display     = MODE_HEIGHT;
    const int v_blank_start = MODE_HEIGHT;
    const int v_blank_end   = MODE_V_TOTAL;
    const int v_sync_start  = MODE_HEIGHT + MODE_V_FRONT_PORCH;
    const int v_sync_end    = MODE_HEIGHT + MODE_V_FRONT_PORCH + MODE_V_SYNC;

    // The standard registers don't have room for all the bits of these
    // values. The rest go in these registers.
    uint8_t reg_05 = 0, reg_07 = 0, reg_09 = 0, reg_ac = 0, reg_ad = 0, reg_ae = 0;

    int value;

    set_index_reg_mask(AST_IO_CRTC_PORT, 0x11, 0x7f, 0x00);

    value = (h_total >> 3) - 5;
    if (value & 0x100) reg_ac |= 0x01;
    set_index_reg(AST_IO_CRTC_PORT, 0x00, value);

    value = (h_display >> 3) - 1;
    if (value & 0x100) reg_ac |= 0x04;
    set_index_reg(AST_IO_CRTC_PORT, 0x01, value);

    value = (h_blank_start >> 3) - 1;
    if (value & 0x100) reg_ac |= 0x10;
    set_index_reg(AST_IO_CRTC_PORT, 0x02, value);

    value = ((h_blank_end >> 3) - 1) & 0x7f;
    if (value & 0x20) reg_05 |= 0x80;
    if (value & 0x40) reg_ad |= 0x01;
    set_index_reg_mask(AST_IO_CRTC_PORT, 0x03, 0xe0, value & 0x1f);

    value = (h_sync_start >> 3) - 1;
    if (value & 0x100) reg_ac |= 0x40;
    set_index_reg(AST_IO_CRTC_PORT, 0x04, value);

    value = ((h_sync_end >> 3) - 1) & 0x3f;
    if (value & 0x20) reg_ad |= 0x04;
    set_index_reg_mask(AST_IO_CRTC_PORT, 0x05, 0x60, (value & 0x1f) | reg_05);

    set_index_reg(AST_IO_CRTC_PORT, 0xac, reg_ac);
    set_index_reg(AST_IO_CRTC_PORT, 0xad, reg_ad);

    set_index_reg_mask(AST_IO_CRTC_PORT, 0xfc, 0xfd, 0x00);

    value = v_total - 2;
    if (value & 0x100) reg_07 |= 0x01;
    if (value & 0x200) reg_07 |= 0x20;
    if (value & 0x400) reg_ae |= 0x01;
    set_index_reg(AST_IO_CRTC_PORT, 0x06, value);

    value = v_sync_start - 1;
    if (value & 0x100) reg_07 |= 0x04;
    if (value & 0x200) reg_07 |= 0x80;
    if (value & 0x400) reg_ae |= 0x08;
    set_index_reg(AST_IO_CRTC_PORT, 0x10, value);

    value = (v_sync_end - 1) & 0x3f;
    if (value & 0x10) reg_ae |= 0x20;
    if (value & 0x20) reg_ae |= 0x40;
    set_index_reg_mask(AST_IO_CRTC_PORT, 0x11, 0x70, value & 0xf);

    value = v_display - 1;
    if (value & 0x100) reg_07 |= 0x02;
    if (value & 0x200) reg_07 |= 0x40;
    if (value & 0x400) reg_ae |= 0x02;
    set_index_reg(AST_IO_CRTC_PORT, 0x12, value);

    value = v_blank_start - 1;
    if (value & 0x100) reg_07 |= 0x08;
    if (value & 0x200) reg_09 |= 0x20;
    if (value & 0x400) reg_ae |= 0x04;
    set_index_reg(AST_IO_CRTC_PORT, 0x15, value);

    value = v_blank_end - 1;
    if (value & 0x100) reg_ae |= 0x10;
    set_index_reg(AST_IO_CRTC_PORT, 0x16, value);

    set_index_reg(AST_IO_CRTC_PORT, 0x07, reg_07);
    set_index_reg_mask(AST_IO_CRTC_PORT, 0x09, 0xdf, reg_09);
    set_index_reg(AST_IO_CRTC_PORT, 0xae, reg_ae | 0x80);

    set_index_reg_mask(AST_IO_CRTC_PORT, 0xb6, 0x3f, 0x00);

    // Write protect registers 0 to 7 again.
    set_index_reg_mask(AST_IO_CRTC_PORT, 0x11, 0x7f, 0x80);
}

static void set_mode(void)
{
    // Record the mode in the scratch registers, as the video BIOS would.
    set_index_reg(AST_IO_CRTC_PORT, 0x8d, MODE_REFRESH_INDEX);
    set_index_reg(AST_IO_CRTC_PORT, 0x8e, MODE_ID);
    set_index_reg(AST_IO_CRTC_PORT, 0x91, 0x00);

    set_index_reg(AST_IO_CRTC_PORT, 0xa1, 0x06);

    set_std_regs();
    set_timing_regs();

    // The pixel clock.
    set_index_reg(AST_IO_CRTC_PORT, 0xc0, MODE_DCLK_PARAM1);
    set_index_reg(AST_IO_CRTC_PORT, 0xc1, MODE_DCLK_PARAM2);
    set_index_reg_mask(AST_IO_CRTC_PORT, 0xbb, 0x0f, (MODE_DCLK_PARAM3 & 0xc0) | ((MODE_DCLK_PARAM3 & 0x3) << 4));

    // The display FIFO thresholds.
    set_index_reg(AST_IO_CRTC_PORT, 0xa7, 0x78);
    set_index_reg(AST_IO_CRTC_PORT, 0xa6, 0x60);

    // Negative horizontal and vertical sync.
    io_write(AST_IO_MISC_PORT_WRITE, io_read(AST_IO_MISC_PORT_READ) | 0xc0);

    // Turn the sync signals on.
    set_index_reg_mask(AST_IO_CRTC_PORT, 0xb6, 0xfc, 0x00);

    // 32 bits per pixel.
    set_index_reg_mask(AST_IO_CRTC_PORT, 0xa0, 0x8f, 0x70);
    set_index_reg_mask(AST_IO_CRTC_PORT, 0xa3, 0xf0, 0x08);
    set_index_reg_mask(AST_IO_CRTC_PORT, 0xa8, 0xfd, 0x02);
    set_index_reg(AST_IO_CRTC_PORT, 0x8c, MODE_COLOR_INDEX << 4);
    set_index_reg(AST_IO_CRTC_PORT, 0x91, 0x00);

    // A linear colour look-up table. The chip needs a read between writes.
    for (int i = 0; i < 256; i++) {
        io_write(AST_IO_DAC_INDEX_WRITE, i);
        (void)io_read(AST_IO_SEQ_PORT);
        for (int j = 0; j < 3; j++) {
            io_write(AST_IO_DAC_DATA, i);
            (void)io_read(AST_IO_SEQ_PORT);
        }
    }

    // The line length, in units of 8 bytes.
    set_index_reg(AST_IO_CRTC_PORT, 0x13, (MODE_STRIDE >> 3) & 0xff);
    set_index_reg(AST_IO_CRTC_PORT, 0xb0, (MODE_STRIDE >> 11) & 0x3f);

    // Display from the start of the frame buffer.
    set_index_reg(AST_IO_CRTC_PORT, 0x0d, 0x00);
    set_index_reg(AST_IO_CRTC_PORT, 0x0c, 0x00);
    set_index_reg(AST_IO_CRTC_PORT, 0xaf, 0x00);

    // Turn the screen on.
    set_index_reg_mask(AST_IO_SEQ_PORT, 0x01, 0xdf, 0x00);
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

bool ast_init(int device)
{
    uintptr_t fb_size   = 0;
    uintptr_t regs_size = 0;
    uintptr_t fb_addr   = pci_enable_memory(device, PCI_BAR0_REG, &fb_size);
    uintptr_t regs_addr = pci_enable_memory(device, PCI_BAR1_REG, &regs_size);
    if (fb_addr == 0 || regs_addr == 0 || fb_size < MODE_STRIDE * MODE_HEIGHT || regs_size < AST_REGS_SIZE) {
        return false;
    }
    uintptr_t regs = map_region(regs_addr, AST_REGS_SIZE, false);
    if (regs == 0) {
        return false;
    }
    io_base = regs + AST_IO_OFFSET;

    // If the VGA function isn't enabled, nothing has used the chip since
    // it was reset, and we need to enable it to get at the other registers.
    bool was_reset = !(io_read(AST_IO_VGA_ENABLE_PORT) & 0x01);
    if (was_reset) {
        io_write(AST_IO_VGA_ENABLE_PORT, 0x01);
        io_write(AST_IO_MISC_PORT_WRITE, 0x01);
    }

    // Unlock the extended registers, and check they are there. If the
    // device isn't responding, everything reads as all ones.
    set_index_reg(AST_IO_CRTC_PORT, 0x80, 0xa8);
    set_index_reg(AST_IO_CRTC_PORT, 0xa1, 0x06);
    if (get_index_reg(AST_IO_CRTC_PORT, 0xa1) != 0x06) {
        return false;
    }

    // On the machines we support, the BMC initialises the rest of the chip
    // (and blocks our access to it), so the graphics registers are all we
    // need to set up. The BMC records what is connected to the chip's video
    // outputs in a scratch register: if that is a digital transmitter, the
    // digital video output needs to be enabled.
    if (was_reset) {
        bool digital_output = (get_index_reg(AST_IO_CRTC_PORT, 0xd1) & AST_TX_TYPE_MASK) == AST_TX_TYPE_DVO;
        set_default_ext_regs();
        if (digital_output) {
            set_index_reg_mask(AST_IO_CRTC_PORT, 0xa3, 0xcf, 0x80);
        }
    }

    set_mode();

    fdt_set_frame_buffer(fb_addr, MODE_WIDTH, MODE_HEIGHT, MODE_DEPTH, MODE_STRIDE);
    return true;
}
