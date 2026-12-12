// SPDX-License-Identifier: GPL-2.0-only

/* memtest86+ adaptation: Realtek MII helpers extracted for the polled driver. */
#include "phy.h"
#include "io.h"
#include "../../lib/unistd.h"

/* RTL816x PHYAR register and the 5-bit MII register field. */
#define NET_PHYAR          0x60
#define NET_PHYAR_GO       0x80000000u
#define NET_PHYAR_POLLS    500
#define NET_MII_REG_MAX    31
#define NET_MII_BMCR_RESET 0x8000
/* Advertise 1000BASE-T and 10/100 Mbps half/full duplex, then restart
 * auto-negotiation at 100 Mbps. */
#define NET_MII_CTRL1000_ADVERTISE_ALL 0x0300
#define NET_MII_ADVERTISE_10_100       0x01e0
#define NET_MII_BMCR_RESTART_AN_100    0x1200

/* The RTL816x PHYAR register requires a 20us delay after a read or write
 * completes and before the next command is issued.  Without it the PHYAR
 * engine can deadlock and never complete the following transaction.
 */
#define NET_PHYAR_EXIT_DELAY_US 20

static bool net_phyar_wait(net_interface_t *n, bool expect_set, uint32_t *value)
{
    for (unsigned i = 0; i < NET_PHYAR_POLLS; i++) {
        uint32_t data = net_read32(n->mmio + NET_PHYAR);
        if (!!(data & NET_PHYAR_GO) == expect_set) {
            if (value) {
                *value = data;
            }
            usleep(NET_PHYAR_EXIT_DELAY_US);
            return true;
        }
        usleep(1);
    }
    /* The engine may complete just after the timeout, so keep the same gap. */
    usleep(NET_PHYAR_EXIT_DELAY_US);
    return false;
}

/* memtest86+ adaptation: read/write helpers for the Realtek MII register. */
bool net_phy_read(net_interface_t *n, unsigned phy, unsigned reg, uint16_t *value)
{
    (void)phy;
    if (!n || !n->mmio || n->resources.controller.driver != NET_DRIVER_REALTEK || reg > NET_MII_REG_MAX) {
        return false;
    }
    net_write32(n->mmio + NET_PHYAR, reg << 16);
    uint32_t data;
    if (!net_phyar_wait(n, true, &data)) {
        return false;
    }
    *value = data;
    return true;
}

bool net_phy_write(net_interface_t *n, unsigned phy, unsigned reg, uint16_t value)
{
    (void)phy;
    if (!n || !n->mmio || n->resources.controller.driver != NET_DRIVER_REALTEK || reg > NET_MII_REG_MAX) {
        return false;
    }
    net_write32(n->mmio + NET_PHYAR, NET_PHYAR_GO | (reg << 16) | value);
    return net_phyar_wait(n, false, NULL);
}

/* memtest86+ adaptation: bounded auto-negotiation restart. */
bool net_mii_restart(net_interface_t *n, unsigned phy, bool gigabit)
{
    if (!net_phy_write(n, phy, NET_MII_BMCR, NET_MII_BMCR_RESET)) {
        return false;
    }
    uint16_t value;
    unsigned i;
    for (i = 0; i < 100; i++) {
        if (!net_phy_read(n, phy, NET_MII_BMCR, &value)) {
            return false;
        }
        if (!(value & NET_MII_BMCR_RESET)) {
            break;
        }
        usleep(1000);
    }
    if (i == 100) {
        return false;
    }
    if (gigabit && net_phy_read(n, phy, NET_MII_CTRL1000, &value)) {
        net_phy_write(n, phy, NET_MII_CTRL1000, value | NET_MII_CTRL1000_ADVERTISE_ALL);
    }
    (void)net_phy_write(n, phy, NET_MII_MMD_DATA, 0);
    if (!net_phy_read(n, phy, NET_MII_ADVERTISE, &value) ||
        !net_phy_write(n, phy, NET_MII_ADVERTISE, value | NET_MII_ADVERTISE_10_100)) {
        return false;
    }
    return net_phy_write(n, phy, NET_MII_BMCR, NET_MII_BMCR_RESTART_AN_100);
}
