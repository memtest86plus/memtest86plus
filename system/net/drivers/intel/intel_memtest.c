// SPDX-License-Identifier: GPL-2.0-only
#include "intel_memtest.h"
#include "intel_hw.c"
#include "../../dma.h"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <ipxe/timer.h>
#include <string.h>

typedef netdrv_memtest_state_t intel_memtest_state_t;

size_t intel_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct net_device) + sizeof(struct intel_nic);
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += INTEL_NUM_TX_DESC * sizeof(struct intel_descriptor);
#if CONFIG_NET_RX
    bytes += INTEL_NUM_RX_DESC * sizeof(struct intel_descriptor);
#endif
    bytes += 3 * 4096 + 4096;
    return bytes;
}

const struct pci_device_id *intel_memtest_match(uint16_t vendor, uint16_t device)
{
    return intel_hw_id(vendor, device);
}

bool intel_memtest_start(net_interface_t *interface)
{
    intel_memtest_state_t *s = net_memtest_start_prepare(interface, intel_memtest_match, intel_hw_probe, INTEL_BAR_SIZE);
    if (!s) {
        return false;
    }
    s->netdev = pci_get_drvdata(&s->pci);
    if (!s->netdev || intel_hw_open(s->netdev)) {
        intel_hw_remove(&s->pci);
        return false;
    }
    /* memtest86+ adaptation: QEMU's e1000 model defers RX for one second after RCTL.EN is written.
     * Real hardware does not, so apply this only to QEMU's default PCI subsystem ID. */
    if (pci_read_config16(&s->pci, 0x2c) == 0x1af4 && pci_read_config16(&s->pci, 0x2e) == 0x1100) {
        mdelay(1100);
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

enum { INTEL_DIAG_LAST = 15 };
_Static_assert(INTEL_DIAG_LAST < NET_DIAG_WORDS, "intel diagnostics exceed NET_DIAG_WORDS");

static void intel_diag_snapshot(net_interface_t *interface, struct intel_nic *nic)
{
    uint32_t *diag = net_diag_words(interface);
    uint32_t rx_dctl = readl(nic->regs + nic->rx.reg + INTEL_xDCTL);
    uint32_t tx_dctl = readl(nic->regs + nic->tx.reg + INTEL_xDCTL);

    diag[0] = (uint32_t)(nic->flags & 0xffff) | ((uint32_t)(nic->port & 0xffff) << 16);
    diag[1] = readl(nic->regs + INTEL_CTRL);
    diag[2] = readl(nic->regs + INTEL_STATUS);
    diag[3] = readl(nic->regs + INTEL_RCTL);
    diag[4] = readl(nic->regs + INTEL_TCTL);
    diag[5] = readl(nic->regs + nic->rx.reg + INTEL_xDH);
    diag[6] = readl(nic->regs + nic->rx.reg + INTEL_xDT);
    diag[7] = readl(nic->regs + nic->tx.reg + INTEL_xDH);
    diag[8] = readl(nic->regs + nic->tx.reg + INTEL_xDT);
    diag[9] = (uint32_t)nic->rx.map.phys;
    diag[10] = (uint32_t)(nic->rx.map.phys >> 32);
    diag[11] = (uint32_t)nic->tx.map.phys;
    diag[12] = (uint32_t)(nic->tx.map.phys >> 32);
    diag[13] = (nic->rx.prod & 0xffff) | ((nic->rx.cons & 0xffff) << 16);
    diag[14] = (nic->tx.prod & 0xffff) | ((nic->tx.cons & 0xffff) << 16);
    diag[INTEL_DIAG_LAST] = (rx_dctl & 0xffff) | ((tx_dctl & 0xffff) << 16);
}

void intel_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    intel_diag_snapshot(interface, s->netdev->priv);
}

void intel_memtest_poll(netdrv_memtest_state_t *s)
{
    intel_hw_poll(s->netdev);
}

bool intel_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_NONE, intel_hw_transmit);
}

bool intel_memtest_pending(netdrv_memtest_state_t *s)
{
    struct intel_nic *nic = s->netdev->priv;
    return nic->tx.prod != nic->tx.cons;
}

bool intel_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        intel_hw_close(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    intel_hw_remove(&s->pci);
    s->active = false;
    return true;
}
