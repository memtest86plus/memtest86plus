// SPDX-License-Identifier: GPL-2.0-only
#include "marvell_memtest.h"
#include "atl_hw.c"
#include "atl2_hw.c"
#include "aqc1xx_hw.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t marvell_memtest_state_t;

size_t marvell_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct net_device) + sizeof(struct atl_nic);
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += ATL_RING_SIZE * sizeof(struct atl_desc_tx);
#if CONFIG_NET_RX
    bytes += ATL_RING_SIZE * sizeof(struct atl_desc_rx);
#endif
    bytes += 8192;
    return bytes;
}

const struct pci_device_id *marvell_memtest_match(uint16_t vendor, uint16_t device)
{
    return atl_hw_id(vendor, device);
}

bool marvell_memtest_start(net_interface_t *interface)
{
    marvell_memtest_state_t *s = net_memtest_start_prepare(interface, marvell_memtest_match, atl_probe, 0);
    if (!s) {
        return false;
    }
    s->netdev = pci_get_drvdata(&s->pci);
    if (!s->netdev || atl_open(s->netdev)) {
        atl_remove(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

enum { MARVELL_DIAG_LAST = 15 };
_Static_assert(MARVELL_DIAG_LAST < NET_DIAG_WORDS, "marvell diagnostics exceed NET_DIAG_WORDS");

void marvell_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    struct atl_nic *nic = s->netdev->priv;
    uint32_t *diag = net_diag_words(interface);
    uint32_t link;
    uint32_t firmware;
    uint32_t identity;
    uint32_t rx_errors;

    if (!nic || !nic->regs)
        return;

    if (nic->flags == ATL_FLAG_A2) {
        link = readl(nic->regs + ATL2_MIF_SHARED_BUF_OUT + ATL2_LINK_STS_OUT_OFF);
        firmware = readl(nic->regs + ATL2_MIF_SHARED_BUF_OUT + ATL2_FW_OUT_OFF);
        identity = readl(nic->regs + ATL2_GLB_RST_CTRL2);
        rx_errors = 0;
    } else {
        link = readl(nic->regs + ATL_LINK_ST);
        firmware = readl(nic->regs + ATL_FW_VER);
        identity = readl(nic->regs + 0x1c);
        rx_errors = readl(nic->regs + 0x120);
    }

    diag[0] = (nic->flags & 0xffff) | ((uint32_t)pci_read_config8(&s->pci, 0x08) << 8);
    diag[1] = link;
    diag[2] = firmware;
    diag[3] = identity;
    diag[4] = (uint32_t)nic->tx_ring.map.phys;
    diag[5] = (uint32_t)(nic->tx_ring.map.phys >> 32);
    diag[6] = (uint32_t)nic->rx_ring.map.phys;
    diag[7] = (uint32_t)(nic->rx_ring.map.phys >> 32);
    diag[8] = (nic->tx_ring.sw_head & 0xffff) | ((nic->tx_ring.sw_tail & 0xffff) << 16);
    diag[9] = (nic->rx_ring.sw_head & 0xffff) | ((nic->rx_ring.sw_tail & 0xffff) << 16);
    diag[10] = readl(nic->regs + 0x6800);
    diag[11] = readl(nic->regs + 0x8800);
    diag[12] = readl(nic->regs + 0x6818);
    diag[13] = rx_errors;
    diag[14] = nic->link_state;
    diag[MARVELL_DIAG_LAST] = nic->mbox_addr;
}

void marvell_memtest_poll(netdrv_memtest_state_t *s)
{
    atl_poll(s->netdev);
}

bool marvell_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_PAD, atl_transmit);
}

bool marvell_memtest_pending(netdrv_memtest_state_t *s)
{
    struct atl_nic *nic = s->netdev->priv;
    return nic->tx_ring.sw_head != nic->tx_ring.sw_tail;
}

bool marvell_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        atl_close(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    atl_remove(&s->pci);
    s->active = false;
    return true;
}
