// SPDX-License-Identifier: GPL-2.0-only
#include "skge_memtest.h"
#include "skge_hw.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t skge_memtest_state_t;

size_t skge_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct skge_hw);
    bytes += 2 * (sizeof(struct net_device) + sizeof(struct skge_port));
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += RING_SIZE;
    bytes += NUM_TX_DESC * sizeof(struct skge_element);
#if CONFIG_NET_RX
    bytes += NUM_RX_DESC * sizeof(struct skge_element);
#endif
    bytes += 8192;
    return bytes;
}

const struct pci_device_id *skge_memtest_match(uint16_t vendor, uint16_t device)
{
    return skge_hw_id(vendor, device);
}

bool skge_memtest_start(net_interface_t *interface)
{
    skge_memtest_state_t *s = net_memtest_start_prepare(interface, skge_memtest_match, skge_probe, 0);
    if (!s) {
        return false;
    }
    struct skge_hw *hw = pci_get_drvdata(&s->pci);
    s->netdev = hw ? hw->dev[0] : NULL;
    if (!s->netdev || skge_up(s->netdev)) {
        skge_remove(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

static uint32_t skge_ring_index(const struct skge_ring *ring, const struct skge_element *element)
{
    if (!ring->start || !element) {
        return 0;
    }
    return (uint32_t)(element - ring->start);
}

enum { SKGE_DIAG_LAST = 15 };
_Static_assert(SKGE_DIAG_LAST < NET_DIAG_WORDS, "skge diagnostics exceed NET_DIAG_WORDS");

static void skge_diag_snapshot(net_interface_t *interface, struct skge_port *skge)
{
    struct skge_hw *hw = skge->hw;
    uint32_t *diag = net_diag_words(interface);

    diag[0] = ((uint32_t)hw->chip_id << 24) | ((uint32_t)hw->chip_rev << 16) | ((uint32_t)hw->ports << 8) | hw->phy_type;
    diag[1] = ((uint32_t)hw->copper << 24) | ((uint32_t)hw->phy_addr << 8) | ((uint32_t)skge->flow_control << 4) | skge->flow_status;
    diag[2] = hw->ram_size;
    diag[3] = hw->ram_offset;
    diag[4] = hw->intr_mask;
    diag[5] = skge_read32(hw, B0_CTST);
    diag[6] = skge_read32(hw, B2_GP_IO);
    diag[7] = skge_read8(hw, B2_MAC_CFG);
    diag[8] = ((uint32_t)skge->speed << 16) | ((uint32_t)skge->duplex << 8) | skge->autoneg;
    diag[9] = skge->advertising;
    diag[10] = skge->dma;
    diag[11] = skge_ring_index(&skge->tx_ring, skge->tx_ring.to_use) | (skge_ring_index(&skge->tx_ring, skge->tx_ring.to_clean) << 16);
    diag[12] = skge_ring_index(&skge->rx_ring, skge->rx_ring.to_use) | (skge_ring_index(&skge->rx_ring, skge->rx_ring.to_clean) << 16);
    diag[13] = skge_read32(hw, SK_REG(skge->port, GMAC_CTRL));
    diag[14] = skge_read8(hw, SK_REG(skge->port, GMAC_IRQ_MSK));
    diag[SKGE_DIAG_LAST] = skge_read32(hw, B0_IMSK);
}

void skge_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    skge_diag_snapshot(interface, s->netdev->priv);
}

void skge_memtest_poll(netdrv_memtest_state_t *s)
{
    skge_poll(s->netdev);
}

bool skge_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_PAD, skge_xmit_frame);
}

bool skge_memtest_pending(netdrv_memtest_state_t *s)
{
    struct skge_port *skge = s->netdev->priv;
    return skge->tx_ring.to_use != skge->tx_ring.to_clean;
}

bool skge_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        skge_down(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    skge_remove(&s->pci);
    s->active = false;
    return true;
}
