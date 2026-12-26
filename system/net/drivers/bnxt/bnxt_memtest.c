// SPDX-License-Identifier: GPL-2.0-only
#include "bnxt_memtest.h"
#include "bnxt_hw.c"
#include "../../ipxe/ipxe_compat.h"
#include <ipxe/iobuf.h>
#include <ipxe/netdevice.h>
#include <ipxe/pci.h>
#include <string.h>

typedef netdrv_memtest_state_t bnxt_memtest_state_t;

static void bnxt_diag(net_interface_t *interface, struct bnxt *bp);

/*
 * Every DMA region is aligned independently, so the arena must also cover
 * the padding before each one.  Worst case is (alignment - 1) per
 * allocation: in RX builds three 4K-aligned regions (TX, RX and the compat
 * iobuf data block) and two 256-aligned rings (CQ, NQ); in RX-less builds
 * only the TX data block and CQ ring.  Three 1K-aligned HWRM buffers and
 * five 16-aligned objects (interface, log queue, driver state, net_device
 * and the iobuf array) also contribute, plus the trailing guard.
 *
 * The previous fixed 8 KiB slack came up 16 bytes short for a log target,
 * which made compat_pool_init() fail.  bnxt_post_rx_buffers() then posted
 * no buffers while the interface still opened with an active link, so both
 * RX and TX were dead.
 */
#define BNXT_ARENA_ALIGN_SLACK 16384

size_t bnxt_memtest_memory_size(void)
{
    size_t bytes = sizeof(netdrv_memtest_state_t);
    bytes += sizeof(struct net_device) + sizeof(struct bnxt);
    bytes += IPXE_COMPAT_IOBUF_COUNT * (sizeof(struct io_buffer) + IPXE_COMPAT_IOBUF_SIZE);
    bytes += TX_RING_BUFFER_SIZE + CQ_RING_BUFFER_SIZE;
#if CONFIG_NET_RX
    bytes += RX_RING_BUFFER_SIZE + NQ_RING_BUFFER_SIZE;
#endif
    bytes += REQ_BUFFER_SIZE + RESP_BUFFER_SIZE + DMA_BUFFER_SIZE;
    bytes += BNXT_ARENA_ALIGN_SLACK;
    return bytes;
}

const struct pci_device_id *bnxt_memtest_match(uint16_t vendor, uint16_t device)
{
    const struct pci_device_id *id = bnxt_hw_id(vendor, device);
#if !CONFIG_NET_RX
    /* memtest86+ adaptation: RX-less firmware setup is validated only on
     * BCM57416 (14e4:16d8).  All other bnxt models remain NET_RX=1 only. */
    if (vendor != 0x14e4 || device != 0x16d8) {
        return NULL;
    }
#endif
#if BNXT_VF_SUPPORT
    return id;
#else
    /* Virtual Functions are guest partitions; a host memory test must never claim one. */
    if (id && (id->driver_data & BNXT_FLAG_PCI_VF)) {
        return NULL;
    }
    return id;
#endif
}

bool bnxt_memtest_start(net_interface_t *interface)
{
    bnxt_memtest_state_t *s = net_memtest_start_prepare(interface, bnxt_memtest_match, bnxt_init_one, 0);
    if (!s) {
        return false;
    }
    s->netdev = pci_get_drvdata(&s->pci);
    if (!s->netdev || bnxt_open(s->netdev)) {
        bnxt_diag(interface, s->netdev ? s->netdev->priv : NULL);
        bnxt_remove_one(&s->pci);
        return false;
    }
    memcpy(interface->mac, s->netdev->ll_addr, sizeof(interface->mac));
    s->active = true;
    return true;
}

enum { BNXT_DIAG_LAST = 16 };
_Static_assert(BNXT_DIAG_LAST < NET_DIAG_WORDS, "bnxt diagnostics exceed NET_DIAG_WORDS");

static void bnxt_diag(net_interface_t *interface, struct bnxt *bp)
{
    if (!bp) {
        return;
    }
    uint32_t *diag = net_diag_words(interface);
    diag[0] = bp->chip_num;
    diag[1] = bp->chip_id;
    diag[2] = (uint32_t)bp->pf_num | ((uint32_t)bp->port_idx << 8) | ((uint32_t)bp->queue_id << 16);
    diag[3] = bp->flags;
    diag[4] = bp->hwrm_cmd_timeout | ((uint32_t)bp->hwrm_spec_code << 16);
    diag[5] = (uint32_t)bp->last_resp_code | ((uint32_t)bp->seq_id << 16);
    diag[6] = (uint32_t)bp->link_status | ((uint32_t)bp->current_link_speed << 16);
    diag[7] = bp->link_set;
    diag[8] = (uint32_t)bp->tx.prod_id | ((uint32_t)bp->tx.cons_id << 16);
    diag[9] = (uint32_t)bp->rx.cons_id | ((uint32_t)bp->rx.ring_cnt << 16);
    diag[10] = (uint32_t)bp->cq.cons_id | ((uint32_t)bp->cq.ring_cnt << 16);
    diag[11] = (uint32_t)bp->nq.cons_id | ((uint32_t)bp->nq.ring_cnt << 16);
    diag[12] = (uint32_t)bp->tx.ring_cnt | ((uint32_t)bp->rx.iob_cnt << 16);
    diag[13] = (uint32_t)bp->tx_mapping.phys;
    diag[14] = (uint32_t)(bp->tx_mapping.phys >> 32);
    diag[15] = (uint32_t)bp->rx_mapping.phys;
    diag[BNXT_DIAG_LAST] = (uint32_t)(bp->rx_mapping.phys >> 32);
}

void bnxt_memtest_diag(net_interface_t *interface, netdrv_memtest_state_t *s)
{
    bnxt_diag(interface, s->netdev->priv);
}

static void bnxt_memtest_recovery_cleanup(netdrv_memtest_state_t *s,
                                          bool recovery, u16 old_prod,
                                          u16 old_cons)
{
    struct bnxt *bp = s->netdev->priv;

    if (recovery || (bp->tx.prod_id == 0 && bp->tx.cons_id == 0 &&
                     (old_prod != 0 || old_cons != 0))) {
        netdev_tx_reset(s->netdev);
        memset(bp->tx.iob, 0, sizeof(bp->tx.iob));
        bp->tx.prod_id = 0;
        bp->tx.cons_id = 0;
    }
    if (recovery && bp->er.fw_health_status != FW_STATUS_REG_CODE_READY) {
        s->failed = true;
    }
}

void bnxt_memtest_poll(netdrv_memtest_state_t *s)
{
    struct bnxt *bp = s->netdev->priv;
    bool recovery = bp->er.er_rst_on || bp->er.er_initiate;
    u16 old_prod = bp->tx.prod_id;
    u16 old_cons = bp->tx.cons_id;

    bnxt_poll(s->netdev);
    bnxt_memtest_recovery_cleanup(s, recovery, old_prod, old_cons);
}

static int bnxt_memtest_xmit(struct net_device *netdev, struct io_buffer *iobuf)
{
    int rc = bnxt_tx(netdev, iobuf);
    return rc == -EBUSY ? -EIO : rc;
}

bool bnxt_memtest_transmit(netdrv_memtest_state_t *s, const void *frame, size_t length)
{
    return net_memtest_transmit_frame(s->netdev, frame, length, NET_MEMTEST_TX_NONE, bnxt_memtest_xmit);
}

bool bnxt_memtest_pending(netdrv_memtest_state_t *s)
{
    struct bnxt *bp = s->netdev->priv;
    return bp->tx.prod_id != bp->tx.cons_id;
}

bool bnxt_memtest_stop(netdrv_memtest_state_t *s)
{
    /* Idempotent: a failed start or repeated stop may reach here. */
    if (!s || !s->active) {
        return true;
    }
    if (s->netdev) {
        bnxt_close(s->netdev);
        netdev_tx_reset(s->netdev);
    }
    bnxt_remove_one(&s->pci);
    s->active = false;
    return true;
}
