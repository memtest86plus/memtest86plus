// SPDX-License-Identifier: GPL-2.0
//
// Netlog driver for Realtek RTL8168/8111 and RTL8125, and for the RTL8139C+
// emulated by QEMU. Register use follows the Linux driver r8169 and the iPXE
// driver realtek.

#include <stdbool.h>
#include <stdint.h>

#include "unistd.h"

#include "netdrv.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define DESC_OWN        0x80000000
#define DESC_EOR        0x40000000
#define DESC_FS         0x20000000
#define DESC_LS         0x10000000

#define REG_TNPDS       0x20
#define REG_CR          0x37
#define CR_RST          0x10
#define CR_TE           0x04
#define CR_RE           0x08
#define REG_TPPOLL      0x38            // 8168
#define REG_TPPOLL_8125 0x90
#define REG_TPPOLL_8139 0xd9
#define TPPOLL_NPQ      0x40
#define REG_TCR         0x40
#define REG_RCR         0x44
#define RCR_ACCEPT      0x3f
#define REG_9346CR      0x50
#define REG_CONFIG1     0x52
#define REG_CONFIG2     0x53
#define REG_CONFIG3     0x54
#define REG_CONFIG5     0x56
#define REG_PHYAR       0x60
#define REG_PHYSTATUS   0x6c
#define PHYSTATUS_LINK  0x02
#define REG_MAC_OCP     0xb0
#define REG_PHY_OCP     0xb8
#define REG_MCU         0xd3
#define MCU_OOB         0x80
#define MCU_LINK_LIST   0x02
#define REG_INT_CFG0_8125    0x34
#define REG_INT_CFG1_8125    0x7a
#define REG_RSS_CTRL_8125    0x4500
#define REG_Q_NUM_CTRL_8125  0x4800
#define REG_CPCR        0xe0
#define REG_RNRDS       0xe4
#define REG_MAX_TX      0xec
#define REG_MISC        0xf0
#define MISC_RXDV_GATED 0x00080000

#define RX_DESC_OFFSET  3840            // unused end of the DMA page, stays zero

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

typedef volatile struct {
    uint32_t    flags;
    uint32_t    vlan;
    uint64_t    addr;
} tx_desc_t;

typedef enum { NIC_8139, NIC_8168, NIC_8125 } nic_type_t;

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static nic_type_t       nic_type;
static uintptr_t        regs = 0;
static unsigned int     xid = 0;
static tx_desc_t        *ring = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static uint8_t  r8 (int reg) { return *(volatile uint8_t  *)(regs + reg); }
static uint16_t r16(int reg) { return *(volatile uint16_t *)(regs + reg); }
static uint32_t r32(int reg) { return *(volatile uint32_t *)(regs + reg); }
static void w8 (int reg, uint8_t  val) { *(volatile uint8_t  *)(regs + reg) = val; }
static void w16(int reg, uint16_t val) { *(volatile uint16_t *)(regs + reg) = val; }
static void w32(int reg, uint32_t val) { *(volatile uint32_t *)(regs + reg) = val; }

static bool rtl_match(uint16_t vendor_id, uint16_t device_id, uint8_t revision)
{
    if (vendor_id != 0x10ec) return false;
    return device_id == 0x8168 || device_id == 0x8161 || device_id == 0x8125 || (device_id == 0x8139 && revision >= 0x20);
}

static bool phy_uses_ocp(void)
{
    if (nic_type == NIC_8125) return true;
    switch (xid & 0x7cf) {      // 8168G and later
      case 0x4c0: case 0x502: case 0x509: case 0x541: case 0x54a: case 0x54b: case 0x5c8: case 0x6c0:
        return true;
      default:
        return false;
    }
}

static bool has_auto_fifo(void)
{
    return phy_uses_ocp() || (xid & 0x7c8) == 0x2c8 || (xid & 0x7c0) == 0x480;    // 8168E-VL and later
}

static uint16_t phy_read(int reg)
{
    w32(REG_PHY_OCP, (uint32_t)reg << 15);
    for (int tries = 10; !(r32(REG_PHY_OCP) & 0x80000000) && tries > 0; tries--) usleep(25);
    return r32(REG_PHY_OCP);
}

// The 8125 dropped the transmitter again when it was enabled alone, so enable both like Linux.
// The receiver accepts nothing and its only descriptor does not belong to the card.
static void enable_8125(void)
{
    w8(REG_CR, CR_TE | CR_RE);
    w32(REG_RCR, r32(REG_RCR) & ~RCR_ACCEPT);
}

static bool link_is_up(void)
{
    if (nic_type == NIC_8139 || (r8(REG_PHYSTATUS) & PHYSTATUS_LINK)) return true;
    // Linux asks the PHY of the 8125, too. The link bit latches low, so read it twice.
    return nic_type == NIC_8125 && phy_read(0xa402) != 0xffff && (phy_read(0xa402) & 0x0004);
}

static void restart_phy(void)
{
    const uint16_t bmcr = 0x1200;       // autonegotiate, restart, not powered down
    if (phy_uses_ocp()) {
        w32(REG_PHY_OCP, 0x80000000 | (0xa400 << 15) | bmcr);
    } else {
        w32(REG_PHYAR, 0x80000000 | bmcr);
    }
    usleep(1000);
}

static uint16_t mac_read(int reg)
{
    w32(REG_MAC_OCP, (uint32_t)reg << 15);
    return r32(REG_MAC_OCP);
}

static void mac_write(int reg, uint16_t val)
{
    w32(REG_MAC_OCP, 0x80000000 | (uint32_t)reg << 15 | val);
}

static void mac_modify(int reg, uint16_t clear, uint16_t set)
{
    mac_write(reg, (mac_read(reg) & ~clear) | set);
}

static void wait_fifo_ready(void)
{
    for (int tries = 42; !(r8(REG_MCU) & MCU_LINK_LIST) && tries > 0; tries--) usleep(100);
}

// After rtl_hw_init_8125() and rtl_hw_start_8125_common() in Linux, without the receiver.
static void setup_8125(void)
{
    const bool is_b = (xid & 0x7cf) == 0x641;

    w32(REG_MISC, r32(REG_MISC) | MISC_RXDV_GATED);
    usleep(2000);
    w8(REG_CR, r8(REG_CR) & ~0x0c);
    usleep(1000);
    w8(REG_MCU, r8(REG_MCU) & ~MCU_OOB);
    mac_modify(0xe8de, 0x4000, 0);
    wait_fifo_ready();
    mac_write(0xc0aa, 0x07d0);
    mac_write(0xc0a6, 0x0150);
    mac_write(0xc01e, 0x5555);
    wait_fifo_ready();

    w8(REG_INT_CFG0_8125, 0);
    for (int reg = 0xa00; reg < (is_b ? 0xa80 : 0xb00); reg += 4) w32(reg, 0);
    if (is_b) w16(REG_INT_CFG1_8125, 0);

    w16(0x382, 0x221b);
    w32(REG_RSS_CTRL_8125, 0);
    w16(REG_Q_NUM_CTRL_8125, 0);
    mac_modify(0xd40a, 0x0010, 0);                      // no power saving of the PHY interface (UPS)
    w8(REG_CONFIG1, r8(REG_CONFIG1) & ~0x10);
    mac_write(0xc140, 0xffff);
    mac_write(0xc142, 0xffff);
    mac_modify(0xd3e2, 0x0fff, 0x03a9);
    mac_modify(0xd3e4, 0x00ff, 0);
    mac_modify(0xe860, 0, 0x0080);
    mac_modify(0xeb58, 0x0001, 0);                      // use the descriptor format of the 8168
    mac_modify(0xe614, 0x0700, is_b ? 0x0200 : 0x0300);
    mac_modify(0xe63e, 0x0c30, is_b ? 0 : 0x0020);
    mac_modify(0xc0b4, 0, 0x000c);
    mac_modify(0xeb6a, 0x00ff, 0x0033);
    mac_modify(0xeb50, 0x03e0, 0x0040);
    mac_modify(0xe056, 0x00f0, 0);
    mac_modify(0xe040, 0x1000, 0);
    mac_modify(0xea1c, 0x0003, 0x0001);
    mac_modify(0xea1c, 0x0004, 0);
    mac_modify(0xe0c0, 0x4f0f, 0x4403);
    mac_modify(0xe052, 0x0080, 0x0068);
    mac_modify(0xd430, 0x0fff, 0x047f);
    mac_modify(0xeb54, 0, 0x0001);
    usleep(1);
    mac_modify(0xeb54, 0x0001, 0);
    w16(0x1880, r16(0x1880) & ~0x0030);
    mac_write(0xe098, 0xc302);
    for (int tries = 10; (mac_read(0xe00e) & 0x2000) && tries > 0; tries--) usleep(1000);
    w32(REG_MISC, r32(REG_MISC) & ~MISC_RXDV_GATED);
}

static bool rtl_init(uint16_t device_id, uintptr_t mmio, uintptr_t dma_page)
{
    nic_type = device_id == 0x8125 ? NIC_8125 : device_id == 0x8139 ? NIC_8139 : NIC_8168;
    regs = mmio;
    ring = (tx_desc_t *)dma_page;

    if (nic_type == NIC_8125) {         // mask and acknowledge interrupts
        w32(0x38, 0);
        w32(0x3c, 0xffffffff);
    } else {
        w16(0x3c, 0);
        w16(0x3e, 0xffff);
    }

    w8(REG_CR, CR_RST);
    int tries = 100;
    while ((r8(REG_CR) & CR_RST) && --tries > 0) usleep(1000);
    if (tries == 0) return false;

    xid = (r32(REG_TCR) >> 20) & 0xfcf;

    w8(REG_9346CR, 0xc0);               // unlock the configuration registers
    if (nic_type == NIC_8139) {
        w16(REG_CPCR, r16(REG_CPCR) | 0x0001);
    } else {
        w8(REG_CONFIG5, r8(REG_CONFIG5) & ~0x01);       // no ASPM
        w8(REG_CONFIG2, r8(REG_CONFIG2) & ~0x80);       // no clock request
        w8(REG_CONFIG3, r8(REG_CONFIG3) & ~0x02);       // not ready to enter L2/L3
        w32(REG_MISC, r32(REG_MISC) & ~MISC_RXDV_GATED);
        if (nic_type == NIC_8168) w8(REG_MAX_TX, has_auto_fifo() ? 0x27 : 0x3f);
        if (phy_uses_ocp()) w8(REG_MCU, r8(REG_MCU) & ~MCU_OOB);
    }
    if (nic_type == NIC_8125) setup_8125();

    w32(REG_TNPDS + 4, (uint64_t)(uintptr_t)ring >> 32);
    w32(REG_TNPDS, (uintptr_t)ring);
    w8(REG_9346CR, 0);

    if (nic_type == NIC_8125) {
        uintptr_t rx = (uintptr_t)ring + RX_DESC_OFFSET;
        w32(REG_RNRDS + 4, (uint64_t)rx >> 32);
        w32(REG_RNRDS, rx);
        enable_8125();
    } else {
        w8(REG_CR, CR_TE);
    }
    // DMA burst, interframe gap, automatic FIFO
    w32(REG_TCR, r32(REG_TCR) | 0x03000700 | (has_auto_fifo() ? 0x80 : 0));

    if (!link_is_up()) restart_phy();
    return true;
}

static void rtl_kick(void)
{
    switch (nic_type) {
      case NIC_8125: w16(REG_TPPOLL_8125, 1);          break;
      case NIC_8168: w8(REG_TPPOLL, TPPOLL_NPQ);       break;
      case NIC_8139: w8(REG_TPPOLL_8139, TPPOLL_NPQ);  break;
    }
}

static bool rtl_send(int slot, uintptr_t frame, int length)
{
    tx_desc_t *desc = &ring[slot];
    if (desc->flags & DESC_OWN) return false;
    if (nic_type == NIC_8125 && !(r8(REG_CR) & CR_TE)) enable_8125();

    desc->vlan = 0;
    desc->addr = frame;
    __asm__ __volatile__ ("sfence" : : : "memory");
    desc->flags = DESC_OWN | DESC_FS | DESC_LS | (slot == NETDRV_SLOTS - 1 ? DESC_EOR : 0) | length;
    __asm__ __volatile__ ("sfence" : : : "memory");

    rtl_kick();
    return true;
}

static bool rtl_slot_busy(int slot)
{
    return (ring[slot].flags & DESC_OWN) != 0;
}

static void rtl_stop(void)
{
    w8(REG_CR, CR_RST);
}

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

const netdrv_t netdrv_realtek = {
    .match      = rtl_match,
    .init       = rtl_init,
    .link_is_up = link_is_up,
    .slot_busy  = rtl_slot_busy,
    .kick       = rtl_kick,
    .send       = rtl_send,
    .stop       = rtl_stop,
};
