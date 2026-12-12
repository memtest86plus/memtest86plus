// SPDX-License-Identifier: GPL-2.0-only
#include "tg3_memtest.h"
#include "tg3_core.c"
#include "tg3_hw.c"
#include "tg3_phy.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t tg3_memtest_state_t;

size_t tg3_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct net_device) + sizeof(struct tg3);
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += TG3_HW_STATUS_SIZE;
    bytes += TG3_TX_RING_SIZE * sizeof(struct tg3_tx_buffer_desc);
#if CONFIG_NET_RX
    bytes += TG3_RX_STD_MAX_SIZE_5700 * sizeof(struct tg3_rx_buffer_desc);
    bytes += TG3_RX_RET_MAX_SIZE_5705 * sizeof(struct tg3_rx_buffer_desc);
#endif
    bytes += TG3_TX_RING_SIZE * sizeof(struct ring_info);
    bytes += TEST_BUFFER_SIZE;
    bytes += 8192;
    return bytes;
}

const struct pci_device_id *tg3_memtest_match(uint16_t vendor, uint16_t device)
{
    return tg3_hw_id(vendor, device);
}

bool tg3_memtest_start(net_interface_t *interface)
{
    tg3_memtest_state_t *s = net_memtest_start_prepare(interface, tg3_memtest_match, tg3_init_one, 0);
    if (!s) {
        return false;
    }
    s->netdev = pci_get_drvdata(&s->pci);
    if (!s->netdev || tg3_open(s->netdev)) {
        tg3_remove_one(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

static void tg3_diag_snapshot(net_interface_t *interface, struct tg3 *tp)
{
    uint32_t *diag = net_diag_words(interface);

    diag[0] = tp->pci_chip_rev_id;
    diag[1] = tp->phy_id;
    diag[2] = ((uint32_t)tp->phy_addr << 24) | ((uint32_t)tp->pci_cmd << 8) | tp->pci_cacheline_sz;
    diag[3] = ((uint32_t)tp->link_config.speed << 16) | ((uint32_t)tp->link_config.duplex << 8) | tp->link_config.autoneg;
    diag[4] = ((uint32_t)tp->link_config.active_speed << 16) | ((uint32_t)tp->link_config.active_duplex << 8) | tp->link_config.active_flowctrl;
    diag[5] = tp->mac_mode;
    diag[6] = tp->mi_mode;
    diag[7] = tp->rx_mode;
    diag[8] = tp->tx_mode;
    diag[9] = tp->grc_mode;
    diag[10] = tp->grc_local_ctrl;
    diag[11] = tp->dma_rwctrl;
    diag[12] = (tp->tx_prod & 0xffff) | ((tp->tx_cons & 0xffff) << 16);
    diag[13] = (tp->rx_rcb_ptr & 0xffff) | ((tp->hw_status ? tp->hw_status->idx[0].rx_producer : 0) << 16);
    diag[14] = (uint32_t)tp->tx_desc_map.phys;
    diag[15] = (uint32_t)(tp->tx_desc_map.phys >> 32);
}

void tg3_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    tg3_diag_snapshot(interface, s->netdev->priv);
}

void tg3_memtest_poll(netdrv_memtest_state_t *s)
{
    tg3_poll(s->netdev);
}

bool tg3_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_NONE, tg3_transmit);
}

bool tg3_memtest_pending(netdrv_memtest_state_t *s)
{
    struct tg3 *tp = s->netdev->priv;
    return tp->tx_cons != tp->tx_prod;
}

bool tg3_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        tg3_close(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    tg3_remove_one(&s->pci);
    s->active = false;
    return true;
}
