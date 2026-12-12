// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_NETDEVICE_H
#define IPXE_NETDEVICE_H
#include <stdbool.h>
#include <stdint.h>
#include <ipxe/compiler.h>
#include <ipxe/device.h>
#include <ipxe/dma.h>
#include <ipxe/iobuf.h>
#include <ipxe/refcnt.h>
#include <ipxe/retry.h>

struct net_interface;
struct net_device;

void ipxe_compat_link_changed(struct net_device *netdev, bool up) __ipxe_nonnull(1);

/* memtest86+ adaptation: permanent netdev state stores no movable code pointers. */
#if 0
struct net_device_operations {
    int (*open)(struct net_device *netdev);
    void (*close)(struct net_device *netdev);
    int (*transmit)(struct net_device *netdev, struct io_buffer *iobuf);
    void (*poll)(struct net_device *netdev);
    void (*irq)(struct net_device *netdev, int enable);
};
#endif

#define NETDEV_TX_QUEUE_LEN 32

struct net_device {
    struct device *dev;
    struct dma_device *dma;
#if 0
    struct net_device_operations *op;
#endif
    void *priv;
    struct refcnt refcnt;
    char name[16];
    uint8_t hw_addr[6];
    uint8_t *ll_addr;
    bool link_up;
    struct net_interface *iface;
    struct io_buffer *tx_queue[NETDEV_TX_QUEUE_LEN];
    unsigned int tx_head;
    unsigned int tx_tail;
};

struct net_device *alloc_etherdev(size_t priv_size);
static inline __ipxe_nonnull(1) void netdev_init(struct net_device *netdev) {
    ref_init(&netdev->refcnt);
}
static inline __ipxe_nonnull(1) void netdev_nullify(struct net_device *netdev) {
    (void)netdev;
}
/* Arena memory is reclaimed by net_arena_reset(), not per-netdev. */
static inline __ipxe_nonnull(1) void netdev_put(struct net_device *netdev) {
    (void)netdev;
}
static inline __ipxe_nonnull(1) int register_netdev(struct net_device *netdev) {
    (void)netdev;
    return 0;
}
/* Arena memory is reclaimed by net_arena_reset(), not per-netdev. */
static inline __ipxe_nonnull(1) void unregister_netdev(struct net_device *netdev) {
    (void)netdev;
}
static inline __ipxe_nonnull(1) void netdev_link_up(struct net_device *netdev) {
    netdev->link_up = true;
    ipxe_compat_link_changed(netdev, true);
}
static inline __ipxe_nonnull(1) bool netdev_link_ok(struct net_device *netdev) {
    return netdev->link_up;
}
static inline __ipxe_nonnull(1) uint8_t *netdev_addr(struct net_device *netdev) {
    return netdev->ll_addr;
}
static inline __ipxe_nonnull(1) void netdev_link_down(struct net_device *netdev) {
    netdev->link_up = false;
    ipxe_compat_link_changed(netdev, false);
}
void netdev_rx(struct net_device *netdev, struct io_buffer *iobuf) __ipxe_nonnull(1,2);
#if CONFIG_NET_RX
bool netdev_rx_enabled(struct net_device *netdev);
bool netdev_rx_poll_due(struct net_device *netdev);
#else
static inline bool netdev_rx_enabled(struct net_device *netdev)
{
    (void)netdev;
    return false;
}
static inline bool netdev_rx_poll_due(struct net_device *netdev)
{
    (void)netdev;
    return false;
}
#endif
void netdev_rx_err(struct net_device *netdev, struct io_buffer *iobuf, int rc) __ipxe_nonnull(1);
void netdev_tx_complete_next(struct net_device *netdev) __ipxe_nonnull(1);
void netdev_tx_complete(struct net_device *netdev, struct io_buffer *iobuf) __ipxe_nonnull(1,2);
static inline __ipxe_nonnull(1) void netdev_tx_err(struct net_device *netdev, struct io_buffer *iobuf, int rc) {
    (void)rc;
    if (iobuf) {
        netdev_tx_complete(netdev, iobuf);
    }
}
void netdev_tx_reset(struct net_device *netdev) __ipxe_nonnull(1);
int netdev_tx_enqueue(struct net_device *netdev, struct io_buffer *iobuf) __ipxe_nonnull(1);
static inline __ipxe_nonnull(1,2) int netdev_tx_defer(struct net_device *netdev, struct io_buffer *iobuf) {
    return netdev_tx_enqueue(netdev, iobuf);
}

#endif
