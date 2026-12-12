// SPDX-License-Identifier: GPL-2.0-only
#include "sky2_memtest.h"
#include "sky2_hw.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t sky2_memtest_state_t;

size_t sky2_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct sky2_hw);
    bytes += 2 * (sizeof(struct net_device) + sizeof(struct sky2_port));
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += STATUS_LE_BYTES;
    bytes += 2 * TX_RING_SIZE * sizeof(struct sky2_tx_le);
    bytes += 2 * TX_RING_SIZE * sizeof(struct tx_ring_info);
#if CONFIG_NET_RX
    bytes += 2 * RX_LE_BYTES;
    bytes += 2 * RX_PENDING * sizeof(struct rx_ring_info);
#endif
    bytes += 8192;
    return bytes;
}

const struct pci_device_id *sky2_memtest_match(uint16_t vendor, uint16_t device)
{
    return sky2_hw_id(vendor, device);
}

bool sky2_memtest_start(net_interface_t *interface)
{
    sky2_memtest_state_t *s = net_memtest_start_prepare(interface, sky2_memtest_match, sky2_probe, 0);
    if (!s) {
        return false;
    }
    struct sky2_hw *hw = pci_get_drvdata(&s->pci);
    s->netdev = hw ? hw->dev[0] : NULL;
    if (!s->netdev || sky2_up(s->netdev)) {
        sky2_remove(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

enum { SKY2_DIAG_LAST = 15 };
_Static_assert(SKY2_DIAG_LAST < NET_DIAG_WORDS, "sky2 diagnostics exceed NET_DIAG_WORDS");

static void sky2_diag_snapshot(net_interface_t *interface, struct sky2_port *sky2)
{
    struct sky2_hw *hw = sky2->hw;
    uint32_t *diag = net_diag_words(interface);

    diag[0] = ((uint32_t)hw->chip_id << 24) | ((uint32_t)hw->chip_rev << 16) | ((uint32_t)hw->pmd_type << 8) | hw->ports;
    diag[1] = (uint32_t)hw->flags;
    diag[2] = ((uint32_t)sky2->tx_prod << 16) | sky2->tx_cons;
    diag[3] = ((uint32_t)sky2->rx_put << 16) | sky2->rx_next;
    diag[4] = sky2->rx_data_size;
    diag[5] = sky2->tx_le_map;
    diag[6] = sky2->rx_le_map;
    diag[7] = hw->st_dma;
    diag[8] = hw->st_idx;
    diag[9] = ((uint32_t)sky2->speed << 16) | ((uint32_t)sky2->duplex << 8) | sky2->autoneg;
    diag[10] = ((uint32_t)sky2->flow_mode << 8) | sky2->flow_status;
    diag[11] = sky2->advertising;
    diag[12] = sky2->tx_ring ? sky2->tx_ring[0].mapaddr : 0;
    diag[13] = sky2->rx_ring ? sky2->rx_ring[0].data_addr : 0;
    diag[14] = sky2_read32(hw, B0_CTST);
    diag[SKY2_DIAG_LAST] = sky2_read32(hw, B2_GP_IO);
}

void sky2_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    sky2_diag_snapshot(interface, s->netdev->priv);
}

void sky2_memtest_poll(netdrv_memtest_state_t *s)
{
    sky2_poll(s->netdev);
}

bool sky2_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_PAD, sky2_xmit_frame);
}

bool sky2_memtest_pending(netdrv_memtest_state_t *s)
{
    struct sky2_port *sky2 = s->netdev->priv;
    return sky2->tx_prod != sky2->tx_cons;
}

bool sky2_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        sky2_down(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    sky2_remove(&s->pci);
    s->active = false;
    return true;
}
