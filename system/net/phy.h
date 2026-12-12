// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_PHY_H
#define NET_PHY_H

/* memtest86+ adaptation: public interface for the extracted MII helpers. */
#include "core.h"

#define NET_MII_BMCR 0
#define NET_MII_BMSR 1
#define NET_MII_ADVERTISE 4
#define NET_MII_CTRL1000 9
#define NET_MII_MMD_DATA 14

bool net_phy_read(net_interface_t *interface, unsigned phy, unsigned reg, uint16_t *value);
bool net_phy_write(net_interface_t *interface, unsigned phy, unsigned reg, uint16_t value);
bool net_mii_restart(net_interface_t *interface, unsigned phy, bool gigabit);

#endif
