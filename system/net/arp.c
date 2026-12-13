// SPDX-License-Identifier: GPL-2.0-only

#include "arp.h"
#include "ethernet.h"
#include "packet.h"
#include "protocol.h"
#include "ipv4.h"
#include "time.h"
#include "../../lib/string.h"

#if CONFIG_NET_RX
/* Always use the configured gateway as the next hop; without a gateway,
 * resolve the destination directly. */
static uint32_t neighbor_ip(const net_interface_t *n)
{
    return n->target.gateway_ip ? n->target.gateway_ip : n->target.destination_ip;
}

/* Build an ARP request or reply (RFC 826). The packet is an Ethernet header
 * followed by the 28-byte ARP payload: HTYPE=1 (Ethernet), PTYPE=0x0800
 * (IPv4), HLEN=6, PLEN=4, OPER=1/2, sender MAC/IP and target MAC/IP. A
 * request carries an all-zero target MAC. */
static bool arp_send(net_interface_t *n, uint16_t op, const uint8_t mac[MAC_ADDR_LEN], uint32_t ip)
{
    net_small_packet_t p;
    net_ethernet_header(n, p, mac, ETH_TYPE_ARP);
    uint8_t *a = p + ETH_HEADER_LEN;
    write_be16(a + ARP_HTYPE, ARP_HTYPE_ETHERNET);
    write_be16(a + ARP_PTYPE, ETH_TYPE_IPV4);
    a[ARP_HLEN] = MAC_ADDR_LEN;
    a[ARP_PLEN] = IPV4_ADDR_LEN;
    write_be16(a + ARP_OPER, op);
    memcpy(a + ARP_SHA, n->mac, MAC_ADDR_LEN);
    write_be32(a + ARP_SPA, n->target.source_ip);
    if (op == ARP_OP_REQUEST) {
        memset(a + ARP_THA, 0, MAC_ADDR_LEN);
    } else {
        memcpy(a + ARP_THA, mac, MAC_ADDR_LEN);
    }
    write_be32(a + ARP_TPA, ip);
    return net_ethernet_send(n, p, ARP_PACKET_LEN);
}

/* Rate-limit replies so a peer cannot use this host as an ARP reflector.
 * Replies also respect a pending transmit backoff.  The caller commits the
 * reply slot only after a send attempt that was not merely queue-busy. */
static bool arp_reply_due(net_interface_t *n, uint64_t now)
{
    if (!net_expired(now, net_tx_deadline_load(n))) {
        net_counter_increment(&n->arp_reply_drops);
        return false;
    }
    if (!net_expired(now, n->arp_reply_deadline)) {
        net_counter_increment(&n->arp_reply_drops);
        return false;
    }
    return true;
}
#endif /* CONFIG_NET_RX */

bool net_arp_announce(net_interface_t *n, uint64_t now)
{
#if CONFIG_NET_RX
    if (n->target.neighbor_static) {
        return true;
    }
    if (!net_interface_link_up(n) || !n->target.source_ip || net_send_blocked(n, now)) {
        return false;
    }
    /* Gratuitous request (RFC 5227): sender and target protocol addresses
     * are ours, so peers refresh their cache without outbound traffic. */
    return arp_send(n, ARP_OP_REQUEST, net_broadcast, n->target.source_ip);
#else
    (void)n;
    (void)now;
    return true;
#endif
}

bool net_arp_resolve(net_interface_t *n, uint64_t now)
{
#if CONFIG_NET_RX
    if (n->target.neighbor_static) {
        return __atomic_load_n(&n->neighbor_valid, __ATOMIC_RELAXED);
    }
    if (net_interface_link_up(n)) {
        if (__atomic_load_n(&n->neighbor_valid, __ATOMIC_RELAXED) &&
            !net_expired(now, n->neighbor_expires)) {
            /* Keep a used entry alive, but revalidate eventually so a peer
             * that moved to a new MAC is still found. */
            uint64_t expires = net_deadline(now, NET_NEIGHBOR_LIFETIME_MS);
            n->neighbor_expires = expires < n->neighbor_max ? expires : n->neighbor_max;
            return true;
        }
        net_neighbor_invalidate(n);
        if (!net_expired(now, n->arp_deadline)) {
            return false;
        }
        /* Three one-second attempts, then a longer quiet period. */
        if (__atomic_load_n(&n->arp_retries, __ATOMIC_RELAXED) >= NET_ARP_RETRY_LIMIT) {
            __atomic_store_n(&n->arp_retries, 0, __ATOMIC_RELAXED);
            n->arp_deadline = net_deadline(now, NET_ARP_RETRY_BACKOFF_MS);
            return false;
        }
        if (arp_send(n, ARP_OP_REQUEST, net_broadcast, neighbor_ip(n))) {
            __atomic_fetch_add(&n->arp_retries, 1, __ATOMIC_RELAXED);
            n->arp_deadline = net_deadline(now, NET_ARP_RETRY_MS);
        } else if (!n->tx_busy) {
            /* Rate-limit every real failed attempt, but leave a transient
             * full transmit ring retryable on the next service pass. */
            n->arp_deadline = net_deadline(now, NET_ARP_RETRY_MS);
        }
    }
    return false;
#else
    (void)n;
    (void)now;
    return __atomic_load_n(&n->neighbor_valid, __ATOMIC_RELAXED);
#endif
}

void net_arp_receive(net_interface_t *n, const uint8_t *frame, size_t length)
{
#if CONFIG_NET_RX
    /* A configured neighbour is authoritative and is never learned over. */
    if (n->target.neighbor_static) {
        return;
    }
    if (net_interface_link_up(n)) {
        if (length < ARP_PACKET_LEN) {
            net_counter_increment(&n->rx_drops);
            return;
        }
        /* ARP payload follows the Ethernet header. Require Ethernet/IPv4 ARP,
         * 6-byte MAC and 4-byte IPv4 addresses, a unicast sender, and an ARP
         * sender MAC equal to the Ethernet source. */
        const uint8_t *a = frame + ETH_HEADER_LEN;
        if (read_be16(a + ARP_HTYPE) != ARP_HTYPE_ETHERNET || read_be16(a + ARP_PTYPE) != ETH_TYPE_IPV4 ||
            a[ARP_HLEN] != MAC_ADDR_LEN || a[ARP_PLEN] != IPV4_ADDR_LEN || !net_mac_is_unicast(a + ARP_SHA) ||
            memcmp(a + ARP_SHA, frame + ETH_SRC, MAC_ADDR_LEN)) {
            net_counter_increment(&n->rx_drops);
            return;
        }
        uint16_t op = read_be16(a + ARP_OPER);
        uint32_t source = read_be32(a + ARP_SPA), target = read_be32(a + ARP_TPA);
        if (op != ARP_OP_REQUEST && op != ARP_OP_REPLY) {
            net_counter_increment(&n->rx_drops);
            return;
        }
        if (!source) {
            /* ARP probes use 0.0.0.0 as the sender (RFC 5227); replying would
             * address an invalid host and teach us nothing. */
            return;
        }
        if (!net_ipv4_unicast(source)) {
            /* Multicast, reserved or loopback: never a valid ARP peer. */
            net_counter_increment(&n->rx_drops);
            return;
        }
        if (source == n->target.source_ip) {
            /* Another host is advertising our address; do not reply to it. */
            net_counter_increment(&n->duplicate_ip);
            return;
        }
        uint64_t now = net_now();
        /* Learn from any packet sent by the neighbour, even when it targets
         * another host, so a gateway that moved is picked up without waiting
         * for our next request. */
        if (source == neighbor_ip(n)) {
            /* Learning ends the ARP wait, but must not clear a TX backoff set by
             * a failed transmit. */
            memcpy(n->neighbor, a + ARP_SHA, MAC_ADDR_LEN);
            __atomic_store_n(&n->neighbor_valid, true, __ATOMIC_RELAXED);
            n->neighbor_expires = net_deadline(now, NET_NEIGHBOR_LIFETIME_MS);
            n->neighbor_max = net_deadline(now, NET_NEIGHBOR_MAX_MS);
            __atomic_store_n(&n->arp_retries, 0, __ATOMIC_RELAXED);
        }
        if (target != n->target.source_ip) {
            return;
        }
        /* A link-up or reinit clears arp_retries; still accept a reply
         * addressed to us rather than waiting for the next retry round. */
        if (op == ARP_OP_REPLY && memcmp(a + ARP_THA, n->mac, MAC_ADDR_LEN)) {
            net_counter_increment(&n->rx_drops);
            return;
        }
        if (op == ARP_OP_REQUEST && arp_reply_due(n, now)) {
            /* net_ethernet_send() already counts a genuine failed transmit. */
            bool sent = arp_send(n, ARP_OP_REPLY, a + ARP_SHA, source);
            if (sent || !n->tx_busy) {
                n->arp_reply_deadline = net_deadline(now, NET_ARP_REPLY_MS);
            }
        }
    }
#else
    (void)n;
    (void)frame;
    (void)length;
#endif
}
