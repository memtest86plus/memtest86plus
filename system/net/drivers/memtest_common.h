// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_MEMTEST_COMMON_H
#define NET_MEMTEST_COMMON_H

#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/errno.h>
#include <ipxe/if_ether.h>
#include <ipxe/pci.h>
#include <string.h>
#include "../core.h"
#include "../ipxe/ipxe_compat.h"

typedef struct {
    struct pci_device pci;
    struct net_device *netdev;
    bool active;
    bool failed;
} netdrv_memtest_state_t;

static inline netdrv_memtest_state_t *netdrv_memtest_state(net_interface_t *interface)
{
    return net_arena_cpu(&interface->arena, interface->driver_offset, sizeof(netdrv_memtest_state_t));
}

netdrv_memtest_state_t *net_memtest_start_prepare(
    net_interface_t *interface,
    const struct pci_device_id *(*match)(uint16_t vendor, uint16_t device),
    int (*probe)(struct pci_device *pci),
    uint64_t bar_size);

typedef int (*net_memtest_xmit_t)(struct net_device *, struct io_buffer *);

/* Frame preparation options for net_memtest_transmit_frame(). */
typedef enum {
    NET_MEMTEST_TX_NONE = 0,      /* no extra preparation */
    NET_MEMTEST_TX_PAD = 1u << 0, /* pad to the Ethernet minimum */
} net_memtest_tx_flags_t;

/* Fill the compatibility PCI device from the claimed controller.
 * The driver-specific id supplies driver_data, if the device table has any. */
static inline void net_memtest_pci_init(struct pci_device *pci, net_interface_t *interface, const struct pci_device_id *id)
{
    const net_identity_t *ident = &interface->resources.controller.id;
    pci->iface = interface;
    pci->vendor = interface->resources.controller.vendor;
    pci->device = interface->resources.controller.device;
    pci->command = interface->resources.command;
    pci->busdevfn = PCI_BUSDEVFN(ident->bus, ident->device, ident->function);
    pci->driver_data = id ? id->driver_data : 0;
}

/* Select the first memory BAR large enough for the register window.
 * Returns NULL when no BAR qualifies; the caller keeps membase at zero. */
static inline const net_bar_t *net_memtest_mmio_bar(const net_interface_t *interface, uint64_t min_size)
{
    for (unsigned i = 0; i < interface->resources.bar_count; i++) {
        const net_bar_t *bar = &interface->resources.bars[i];
        if (!(bar->base & 1) && bar->size >= min_size) {
            return bar;
        }
    }
    return NULL;
}

/* Allocate, fill, optionally pad and enqueue a frame, then hand it to the driver.
 * The frame is always queued so driver completion through netdev_tx_complete()
 * or netdev_tx_complete_next() can remove it from the compatibility TX queue. */
static inline bool net_memtest_transmit_frame(struct net_device *netdev, const void *frame, size_t length, net_memtest_tx_flags_t flags, net_memtest_xmit_t xmit)
{
    if ((!frame && length) || length > NET_FRAME_MAX) {
        return false;
    }
    struct io_buffer *iobuf = NULL;
    int rc = alloc_iob_checked(length, &iobuf);
    if (rc) {
        if (netdev->iface) {
            netdev->iface->tx_busy = rc == -ENOBUFS;
        }
        return false;
    }
    memcpy(iobuf->data, frame, length);
    iob_put(iobuf, length);
    if (flags & NET_MEMTEST_TX_PAD) {
        iob_pad(iobuf, ETH_ZLEN);
    }
    rc = netdev_tx_enqueue(netdev, iobuf);
    if (rc) {
        free_iob(iobuf);
        if (netdev->iface) {
            netdev->iface->tx_busy = rc == -ENOBUFS;
        }
        return false;
    }
    rc = xmit(netdev, iobuf);
    if (rc) {
        if (netdev->iface) {
            netdev->iface->tx_busy = rc == -ENOBUFS || rc == -EBUSY;
        }
        netdev_tx_err(netdev, iobuf, rc);
        return false;
    }
    if (netdev->iface) {
        netdev->iface->tx_busy = false;
    }
    return true;
}

#endif
