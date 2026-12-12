// SPDX-License-Identifier: GPL-2.0-only
#include "realtek_memtest.h"
#include "realtek_hw.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t realtek_memtest_state_t;

size_t realtek_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct net_device) + sizeof(struct realtek_nic);
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += RTL_NUM_TX_DESC * sizeof(struct realtek_descriptor);
#if CONFIG_NET_RX
    bytes += RTL_NUM_RX_DESC * sizeof(struct realtek_descriptor);
    bytes += RTL_RXBUF_LEN + RTL_RXBUF_PAD;
#endif
    bytes += 4096;
    return bytes;
}

const struct pci_device_id *realtek_memtest_match(uint16_t vendor, uint16_t device)
{
    return realtek_hw_id(vendor, device);
}

bool realtek_memtest_start(net_interface_t *interface)
{
    uint64_t bar_size = realtek_bar_size(interface->resources.controller.vendor, interface->resources.controller.device);
    realtek_memtest_state_t *s = net_memtest_start_prepare(interface, realtek_memtest_match, realtek_probe, bar_size);
    if (!s) {
        return false;
    }
    s->netdev = pci_get_drvdata(&s->pci);
    if (!s->netdev || realtek_open(s->netdev)) {
        realtek_remove(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

enum { REALTEK_DIAG_LAST = 17 };
_Static_assert(REALTEK_DIAG_LAST < NET_DIAG_WORDS, "realtek diagnostics exceed NET_DIAG_WORDS");

void realtek_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    struct realtek_nic *rtl = s->netdev->priv;
    uint32_t *diag = net_diag_words(interface);
    unsigned int rx_iobufs = 0;

    uint32_t mac_lo;
    uint32_t mac_hi;

    for (unsigned i = 0; i < RTL_NUM_RX_DESC; i++) {
        if (rtl->rx_iobuf[i])
            rx_iobufs++;
    }
    mac_lo =    (uint32_t)rtl->iface->mac[0]
             | ((uint32_t)rtl->iface->mac[1] << 8)
             | ((uint32_t)rtl->iface->mac[2] << 16)
             | ((uint32_t)rtl->iface->mac[3] << 24);
    mac_hi =    (uint32_t)rtl->iface->mac[4]
             | ((uint32_t)rtl->iface->mac[5] << 8);

    /* Compact diagnostic layout: 0 version/flags, 1 PCI ID/revision,
     * 2-5 TCR/RCR/PHY/MSR, 6-9 TX/RX DMA addresses, 10-11 ring indexes,
     * 12-13 MAC, 14-15 RMS/CPCR/MISC, 16 CR/MSR/ISR, 17 recoveries. */
    diag[0] = (rtl->mac_ver << 16) | (rtl->mcfg << 8) |
              (rtl->legacy ? 1u : 0u) |
              (rtl->have_ocp ? 2u : 0u) |
              (rtl->have_phy_regs ? 4u : 0u);
    diag[1] = ((uint32_t)s->pci.device << 16) | pci_read_config8(&s->pci, 0x08);
    diag[2] = readl(rtl->regs + RTL_TCR);
    diag[3] = readl(rtl->regs + RTL_RCR);
    diag[4] = rtl->have_phy_regs ? (rtl->mac_ver == 80 ? readl(rtl->regs + RTL_PHYSTATUS) : readw(rtl->regs + RTL_PHYSTATUS)) : readb(rtl->regs + RTL_MSR);
    diag[5] = (rtl->tppoll << 16) | (rtl->mac_ver >= 80 ? 1u : 0u);
    diag[6] = (uint32_t)rtl->tx.map.phys;
    diag[7] = (uint32_t)(rtl->tx.map.phys >> 32);
    diag[8] = (uint32_t)rtl->rx.map.phys;
    diag[9] = (uint32_t)(rtl->rx.map.phys >> 32);
    diag[10] = (rtl->tx.prod & 0xffff) | ((rtl->tx.cons & 0xffff) << 16);
    diag[11] = (rtl->rx.prod & 0xffff) | ((rtl->rx.cons & 0xffff) << 16);
    diag[12] = mac_lo;
    diag[13] = mac_hi | (rx_iobufs << 16);
    diag[14] = rtl->legacy ? 0 : (readw(rtl->regs + RTL_RMS) | ((uint32_t)readw(rtl->regs + RTL_CPCR) << 16));
    diag[15] = rtl->legacy ? 0 : readl(rtl->regs + RTL_MISC);
    diag[16] =   readb(rtl->regs + RTL_CR) | ((uint32_t)readb(rtl->regs + RTL_MSR) << 8)
               | ((uint32_t)(rtl->have_ocp ? readl(rtl->regs + RTL_ISR_8125) : readw(rtl->regs + RTL_ISR)) << 16);
    diag[REALTEK_DIAG_LAST] = rtl->recoveries;
}

void realtek_memtest_poll(netdrv_memtest_state_t *s)
{
    struct realtek_nic *rtl = s->netdev->priv;
    realtek_poll(s->netdev);
    /* Legacy RTL8139 uses fixed TSAD/RBSTART buffers and has no descriptor ring. */
    if (s->active && !rtl->legacy && !rtl->tx.desc) {
        s->failed = true;
    }
}

bool realtek_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_NONE, realtek_transmit);
}

bool realtek_memtest_pending(netdrv_memtest_state_t *s)
{
    return s->netdev->tx_head != s->netdev->tx_tail;
}

bool realtek_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        realtek_close(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    realtek_remove(&s->pci);
    s->active = false;
    return true;
}
