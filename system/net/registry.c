// SPDX-License-Identifier: GPL-2.0-only

#include "pci.h"



net_driver_t net_driver_match(uint16_t vendor, uint16_t device)
{
    (void)vendor;
    (void)device;
    /* Numeric ID tables arrive with the driver implementations. */
    return NET_DRIVER_NONE;
}
