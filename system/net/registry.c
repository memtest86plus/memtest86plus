// SPDX-License-Identifier: GPL-2.0-only

#include "pci.h"



net_driver_t net_driver_match(uint16_t vendor, uint16_t device)
{
    (void)vendor;
    (void)device;
    /* Numeric ID tables arrive with the driver implementations. */
    return NET_DRIVER_NONE;
}

#include "core.h"
bool net_driver_transmit(net_interface_t *n, const void *frame, size_t length)
{
    (void)n;
    (void)frame;
    (void)length;
    return false;
}
void net_driver_poll(net_interface_t *n)
{
    (void)n;
}
bool net_driver_start(net_interface_t *n)
{
    (void)n;
    return false;
}
bool net_driver_stop(net_interface_t *n)
{
    (void)n;
    return true;
}
