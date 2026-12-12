// SPDX-License-Identifier: GPL-2.0-only
#include "intelx_memtest.h"
#include "../intel/intel_hw.c"
#include "intelx_hw.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t intelx_memtest_state_t;

static void intelx_diag(net_interface_t *interface, struct intel_nic *intel);

size_t intelx_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct net_device) + sizeof(struct intel_nic);
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += INTEL_NUM_TX_DESC * sizeof(struct intel_descriptor);
#if CONFIG_NET_RX
    bytes += INTEL_NUM_RX_DESC * sizeof(struct intel_descriptor);
#endif
    bytes += 4 * 4096;
    return bytes;
}

const struct pci_device_id *intelx_memtest_match(uint16_t vendor, uint16_t device)
{
    return intelx_hw_id(vendor, device);
}

bool intelx_memtest_start(net_interface_t *interface)
{
    intelx_memtest_state_t *s = net_memtest_start_prepare(interface, intelx_memtest_match, intelx_probe, INTEL_BAR_SIZE);
    if (!s) {
        return false;
    }
    s->netdev = pci_get_drvdata(&s->pci);
    if (!s->netdev || intelx_open(s->netdev)) {
        intelx_diag(interface, s->netdev ? s->netdev->priv : NULL);
        intelx_remove(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

enum { INTELX_DIAG_LAST = 15 };
_Static_assert(INTELX_DIAG_LAST < NET_DIAG_WORDS, "intelx diagnostics exceed NET_DIAG_WORDS");

static void intelx_diag(net_interface_t *interface, struct intel_nic *intel)
{
    if (!intel || !intel->regs) {
        return;
    }
    uint32_t *diag = net_diag_words(interface);
    diag[0] = readl(intel->regs + INTELX_CTRL);
    diag[1] = readl(intel->regs + INTELX_LINKS);
    diag[2] = readl(intel->regs + INTELX_RXCTRL);
    diag[3] = readl(intel->regs + INTELX_DMATXCTL);
    diag[4] = readl(intel->regs + INTELX_FCTRL);
    if (intel->rx.reg) {
        diag[5] = readl(intel->regs + intel->rx.reg + INTEL_xDH);
        diag[6] = readl(intel->regs + intel->rx.reg + INTEL_xDT);
    }
    if (intel->tx.reg) {
        diag[7] = readl(intel->regs + intel->tx.reg + INTEL_xDH);
        diag[8] = readl(intel->regs + intel->tx.reg + INTEL_xDT);
    }
    diag[9] = (uint32_t)intel->rx.map.phys;
    diag[10] = (uint32_t)(intel->rx.map.phys >> 32);
    diag[11] = (uint32_t)intel->tx.map.phys;
    diag[12] = (uint32_t)(intel->tx.map.phys >> 32);
    diag[13] = (uint32_t)(intel->rx.prod & 0xffff) | ((uint32_t)(intel->rx.cons & 0xffff) << 16);
    diag[14] = (uint32_t)(intel->tx.prod & 0xffff) | ((uint32_t)(intel->tx.cons & 0xffff) << 16);
    diag[INTELX_DIAG_LAST] = (uint32_t)(intel->flags & 0xffff) | ((uint32_t)(intel->port & 0xffff) << 16);
}

void intelx_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    intelx_diag(interface, s->netdev->priv);
}

void intelx_memtest_poll(netdrv_memtest_state_t *s)
{
    intelx_poll(s->netdev);
}

bool intelx_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_NONE, intel_hw_transmit);
}

bool intelx_memtest_pending(netdrv_memtest_state_t *s)
{
    return s->netdev->tx_head != s->netdev->tx_tail;
}

bool intelx_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        intelx_close(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    intelx_remove(&s->pci);
    s->active = false;
    return true;
}
