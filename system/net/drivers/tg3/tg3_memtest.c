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

/* Diagnostic: how long to watch autoneg before sampling again. */
#define TG3_DIAG_SETTLE_MS 4000
#define TG3_DIAG_SETTLE_STEP_MS 100
_Static_assert(TG3_DIAG_SETTLE_MS % TG3_DIAG_SETTLE_STEP_MS == 0, "tg3 settle window is a whole number of steps");

static uint32_t tg3_diag_readphy(struct tg3 *tp, int reg, uint32_t *errors, unsigned bit)
{
    uint32_t value = 0;
    if (tg3_readphy(tp, reg, &value)) {
        *errors |= 1u << bit;
    }
    return value & 0xffff;
}

enum { TG3_DIAG2_LAST = 28 };
_Static_assert(TG3_DIAG2_LAST < NET_DIAG_WORDS, "tg3 diagnostics exceed NET_DIAG_WORDS");

void tg3_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    struct tg3 *tp = s->netdev->priv;
    tg3_diag_snapshot(interface, tp);

    /* Link diagnostics: the base snapshot is taken immediately after
     * tg3_open(), so autoneg has had no time to resolve. Sample the PHY
     * right away and again after it has settled, to separate an MDIO
     * access failure (APE contention) from "autoneg runs, no link". */
    uint32_t *diag = net_diag_words(interface);
    uint32_t errors = 0;
    uint32_t bmsr = tg3_diag_readphy(tp, MII_BMSR, &errors, 0);
    uint32_t bmcr = tg3_diag_readphy(tp, MII_BMCR, &errors, 1);
    uint32_t advertise = tg3_diag_readphy(tp, MII_ADVERTISE, &errors, 2);
    uint32_t ctrl1000 = tg3_diag_readphy(tp, MII_CTRL1000, &errors, 3);
    uint32_t stat1000 = tg3_diag_readphy(tp, MII_STAT1000, &errors, 4);
    uint32_t aux = tg3_diag_readphy(tp, MII_TG3_AUX_STAT, &errors, 5);

    /* diag2 layout (16-bit MII values packed low/high):
     *  16 early BMSR/BMCR        17 early ADVERTISE/CTRL1000
     *  18 early STAT1000/AUX     19 phy_flags   20 advertising
     *  21 MDIO errors 0..5       22 late BMSR/BMCR
     *  23 late STAT1000/AUX      24 late MDIO errors 0..3
     *  25 settle ms  26 hw_status->status  27 link_ok  28 tp->link_up
     */
    diag[16] = bmsr | (bmcr << 16);
    diag[17] = advertise | (ctrl1000 << 16);
    diag[18] = stat1000 | (aux << 16);
    diag[19] = tp->phy_flags;
    diag[20] = tp->link_config.advertising;
    diag[21] = errors;

    uint64_t started = net_now();
    uint64_t deadline = net_deadline(started, TG3_DIAG_SETTLE_MS);
    uint32_t late_errors = 0;
    uint32_t late_bmsr = 0, late_bmcr = 0;
    do {
        late_bmsr = tg3_diag_readphy(tp, MII_BMSR, &late_errors, 0);
        late_bmcr = tg3_diag_readphy(tp, MII_BMCR, &late_errors, 1);
        if (late_bmsr & BMSR_LSTATUS) {
            break;
        }
        mdelay(TG3_DIAG_SETTLE_STEP_MS);
    } while (!net_expired(net_now(), deadline));

    uint32_t late_stat1000 = tg3_diag_readphy(tp, MII_STAT1000, &late_errors, 2);
    uint32_t late_aux = tg3_diag_readphy(tp, MII_TG3_AUX_STAT, &late_errors, 3);
    uint32_t elapsed = (uint32_t)(net_now() - started);

    diag[22] = late_bmsr | (late_bmcr << 16);
    diag[23] = late_stat1000 | (late_aux << 16);
    diag[24] = late_errors;
    diag[25] = elapsed;
    diag[26] = tp->hw_status ? tp->hw_status->status : 0;
    diag[27] = netdev_link_ok(tp->dev) ? 1 : 0;
    diag[TG3_DIAG2_LAST] = (uint32_t)tp->link_up;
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
