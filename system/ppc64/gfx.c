// SPDX-License-Identifier: GPL-2.0
//
// Display set-up for OpenPOWER machines. See gfx.h.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ast.h"
#include "fdtsetup.h"
#include "mmu.h"
#include "pcidev.h"
#include "vmem.h"

#include "gfx.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define PCI_BAR0_REG            0x10
#define PCI_BAR2_REG            0x18

// The mode we set: big enough for our 80x25 text screen with an 8x16 font,
// and supported by any monitor.

#define MODE_WIDTH              1024
#define MODE_HEIGHT             768
#define MODE_DEPTH              32
#define MODE_STRIDE             (MODE_WIDTH * (MODE_DEPTH / 8))

// The QEMU standard VGA and Bochs display devices. The frame buffer is the
// first memory region and the registers are in the second.

#define PCI_VID_QEMU_VGA        0x1234
#define PCI_DID_QEMU_VGA        0x1111

#define BOCHS_VGA_PORTS         0x400       // VGA ports 0x3c0 upwards (standard VGA device only)
#define BOCHS_DISPI_REGS        0x500       // 16-bit registers
#define BOCHS_ENDIAN_REG        0x604       // 32-bit register
#define BOCHS_REGS_SIZE         0x1000

#define BOCHS_DISPI_XRES        1
#define BOCHS_DISPI_YRES        2
#define BOCHS_DISPI_BPP         3
#define BOCHS_DISPI_ENABLE      4
#define BOCHS_DISPI_VIRT_WIDTH  6
#define BOCHS_DISPI_VIRT_HEIGHT 7
#define BOCHS_DISPI_X_OFFSET    8
#define BOCHS_DISPI_Y_OFFSET    9

#define BOCHS_DISPI_ENABLED     0x01
#define BOCHS_DISPI_LFB_ENABLED 0x40

#define BOCHS_LITTLE_ENDIAN     0x1e1e1e1e

#define VGA_ATTR_INDEX_PORT     0x3c0
#define VGA_STATUS_1_PORT       0x3da
#define VGA_ATTR_VIDEO_ON       0x20

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static inline void write8(uintptr_t addr, uint8_t value)
{
    *(volatile uint8_t *)addr = value;
}

static inline uint8_t read8(uintptr_t addr)
{
    return *(volatile uint8_t *)addr;
}

static inline void write16(uintptr_t addr, uint16_t value)
{
    *(volatile uint16_t *)addr = value;
}

static inline void write32(uintptr_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}

static bool bochs_init(int device)
{
    uintptr_t fb_size   = 0;
    uintptr_t regs_size = 0;
    uintptr_t fb_addr   = pci_enable_memory(device, PCI_BAR0_REG, &fb_size);
    uintptr_t regs_addr = pci_enable_memory(device, PCI_BAR2_REG, &regs_size);
    if (fb_addr == 0 || regs_addr == 0 || fb_size < MODE_STRIDE * MODE_HEIGHT || regs_size < BOCHS_REGS_SIZE) {
        return false;
    }
    uintptr_t regs = map_region(regs_addr, BOCHS_REGS_SIZE, false);
    if (regs == 0) {
        return false;
    }

    // The frame buffer defaults to the byte order the CPU started in.
    write32(regs + BOCHS_ENDIAN_REG, BOCHS_LITTLE_ENDIAN);

    uintptr_t dispi = regs + BOCHS_DISPI_REGS;
    write16(dispi + 2 * BOCHS_DISPI_ENABLE,      0);
    write16(dispi + 2 * BOCHS_DISPI_XRES,        MODE_WIDTH);
    write16(dispi + 2 * BOCHS_DISPI_YRES,        MODE_HEIGHT);
    write16(dispi + 2 * BOCHS_DISPI_BPP,         MODE_DEPTH);
    write16(dispi + 2 * BOCHS_DISPI_VIRT_WIDTH,  MODE_WIDTH);
    write16(dispi + 2 * BOCHS_DISPI_VIRT_HEIGHT, MODE_HEIGHT);
    write16(dispi + 2 * BOCHS_DISPI_X_OFFSET,    0);
    write16(dispi + 2 * BOCHS_DISPI_Y_OFFSET,    0);
    write16(dispi + 2 * BOCHS_DISPI_ENABLE,      BOCHS_DISPI_ENABLED | BOCHS_DISPI_LFB_ENABLED);

    // The standard VGA device also needs its output unblanked. Reading the
    // status port makes the next write to the attribute port set its index.
    uintptr_t vga_ports = regs + BOCHS_VGA_PORTS - VGA_ATTR_INDEX_PORT;
    (void)read8(vga_ports + VGA_STATUS_1_PORT);
    write8(vga_ports + VGA_ATTR_INDEX_PORT, VGA_ATTR_VIDEO_ON);

    fdt_set_frame_buffer(fb_addr, MODE_WIDTH, MODE_HEIGHT, MODE_DEPTH, MODE_STRIDE);
    return true;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void gfx_init(void)
{
    // This is part of the program image, so remains set when the program
    // relocates itself.
    static bool done = false;

    if (done) {
        return;
    }
    done = true;

    // Device memory can't be accessed in real mode.
    if (!mmu_is_enabled()) {
        return;
    }

    for (int i = 0; i < pci_num_devices(); i++) {
        const pci_device_t *device = pci_device(i);
        if (device->vendor_id == PCI_VID_QEMU_VGA && device->device_id == PCI_DID_QEMU_VGA) {
            if (bochs_init(i)) {
                return;
            }
        }
        if (device->vendor_id == PCI_VID_ASPEED && device->device_id == PCI_DID_ASPEED_VGA
                && (device->revision & AST_REVISION_MASK) == AST_REVISION_AST2500) {
            if (ast_init(i)) {
                return;
            }
        }
    }
}
