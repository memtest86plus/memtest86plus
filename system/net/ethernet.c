// SPDX-License-Identifier: GPL-2.0-only

#include "ethernet.h"
#include "arp.h"
#include "protocol.h"
#include "../../lib/string.h"

_Static_assert(ETH_MIN_FRAME_LEN >= ETH_HEADER_LEN, "minimum Ethernet frame includes its header");
_Static_assert(ETH_MIN_FRAME_LEN <= NET_FRAME_MAX, "padded Ethernet frame fits the packet buffer");
_Static_assert(NET_RX_FRAME_MAX >= 64, "RX frame limit is below the Ethernet minimum");
_Static_assert(NET_RX_FRAME_MAX <= NET_FRAME_MAX, "RX frame limit exceeds the packet buffer");

const uint8_t net_broadcast[MAC_ADDR_LEN] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

bool net_mac_is_unicast(const uint8_t mac[MAC_ADDR_LEN])
{
    unsigned any = 0;
    for (unsigned i = 0; i < MAC_ADDR_LEN; i++) {
        any |= mac[i];
    }
    return any && !(mac[0] & 1);
}

/* 14-byte Ethernet header (IEEE 802.3): destination MAC, source MAC and
 * EtherType (0x0806 ARP, 0x0800 IPv4). */
void net_ethernet_header(net_interface_t *n, uint8_t *frame, const uint8_t mac[MAC_ADDR_LEN], uint16_t type)
{
    memcpy(frame + ETH_DST, mac, MAC_ADDR_LEN);
    memcpy(frame + ETH_SRC, n->mac, MAC_ADDR_LEN);
    write_be16(frame + ETH_TYPE, type);
}

bool net_ethernet_send(net_interface_t *n, uint8_t *frame, size_t length)
{
    if (length < ETH_HEADER_LEN || length > NET_FRAME_MAX) {
        net_counter_increment(&n->tx_errors);
        return false;
    }
    if (length < ETH_MIN_FRAME_LEN) {
        memset(frame + length, 0, ETH_MIN_FRAME_LEN - length);
        length = ETH_MIN_FRAME_LEN;
    }
    n->tx_busy = false;
    if (!net_driver_transmit(n, frame, length)) {
        if (!n->tx_busy) {
            net_counter_increment(&n->tx_errors);
        }
        return false;
    }
    return true;
}

#if CONFIG_NET_RX
void net_ethernet_receive(net_interface_t *n, const uint8_t *frame, size_t length)
{
    if (!net_interface_rx_enabled(n)) {
        net_counter_increment(&n->rx_drops);
        return;
    }
    /* Drop undersize/oversize frames.  ARP_PACKET_LEN (42) is the lower
     * bound because it is the smallest frame whose complete Ethernet and
     * ARP headers can be inspected; larger IPv4 frames are always above it. */
    if (length < ARP_PACKET_LEN || length > NET_RX_FRAME_MAX) {
        net_counter_increment(&n->rx_drops);
        return;
    }
    /* Accept only unicast-to-us or broadcast destinations. */
    if (memcmp(frame + ETH_DST, n->mac, MAC_ADDR_LEN) && memcmp(frame + ETH_DST, net_broadcast, MAC_ADDR_LEN)) {
        net_counter_increment(&n->rx_drops);
        return;
    }
    /* IPv4 and other EtherTypes are counted, not parsed.  Check the type
     * before the source so non-ARP floods take the shortest path. */
    if (read_be16(frame + ETH_TYPE) != ETH_TYPE_ARP) {
        net_counter_increment(&n->rx_other);
        return;
    }
    /* ARP parsing requires a unicast sender that is not ourselves. */
    if (!net_mac_is_unicast(frame + ETH_SRC) || !memcmp(frame + ETH_SRC, n->mac, MAC_ADDR_LEN)) {
        net_counter_increment(&n->rx_drops);
        return;
    }
    net_arp_receive(n, frame, length);
}
#endif
