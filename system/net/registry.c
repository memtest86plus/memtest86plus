// SPDX-License-Identifier: GPL-2.0-only

#include "net.h"
#include "pci.h"
#include "core.h"

/* Fixed-width strings avoid relocations in the relocated image. */
static const char driver_names[][8] = {
    [NET_DRIVER_NONE] = "none",
    [NET_DRIVER_INTEL] = "intel",
    [NET_DRIVER_REALTEK] = "realtek",
};

const char *net_driver_name(uint8_t driver)
{
    if (driver >= sizeof(driver_names) / sizeof(driver_names[0])) {
        return "?";
    }
    return driver_names[driver];
}








net_driver_t net_driver_match(uint16_t vendor, uint16_t device)
{
    (void)vendor;
    (void)device;
    return NET_DRIVER_NONE;
}
size_t net_driver_memory(net_driver_t driver)
{
    (void)driver;
    return 0;
}
size_t net_driver_budget(net_driver_t driver)
{
    (void)driver;
    return 0;
}
bool net_driver_start(net_interface_t *n)
{
    (void)n;
    return false;
}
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
bool net_driver_stop(net_interface_t *n)
{
    (void)n;
    return true;
}

bool net_driver_pending(net_interface_t *n)
{
    (void)n;
    return false;
}
