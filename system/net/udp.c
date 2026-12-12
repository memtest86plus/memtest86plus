// SPDX-License-Identifier: GPL-2.0-only

#include "udp.h"
#include "arp.h"
#include "ethernet.h"
#include "ipv4.h"
#include "protocol.h"
#include "time.h"
#include "../../lib/string.h"

bool net_udp_send(net_interface_t *n, const void *data, size_t length)
{
    if (length > NET_PAYLOAD_MAX || (!data && length) || n->state != NET_RUNNING) {
        return false;
    }
    if (!n->link_up) {
        net_counter_increment(&n->link_drops);
        return false;
    }
    uint64_t now = net_now();
    /* tx_deadline is TX-only; net_send_blocked also includes ARP wait. */
    if (net_send_blocked(n, now)) {
        return false;
    }
    if (!net_arp_resolve(n, now)) {
        net_counter_increment(&n->arp_misses);
        return false;
    }
    /* UDP datagram (RFC 768): source/destination ports, length, and a
     * checksum over the IPv4 pseudo-header (source/destination address,
     * zero, protocol 17, UDP length) followed by the UDP header and data.
     * A computed checksum of zero is transmitted as 0xFFFF. */
    net_packet_t packet;
    net_ethernet_header(n, &packet, n->neighbor, ETH_TYPE_IPV4);
    uint8_t *ip = packet.bytes + ETH_HEADER_LEN, *udp = ip + IPV4_HEADER_LEN;
    uint16_t udp_len = (uint16_t)(UDP_HEADER_LEN + length);
    uint16_t id = n->ip_id;
    net_ipv4_header(ip, udp_len, id, n->target.source_ip, n->target.destination_ip);
    write_be16(udp + UDP_SPORT, n->target.source_port);
    write_be16(udp + UDP_DPORT, n->target.destination_port);
    write_be16(udp + UDP_LEN, udp_len);
    write_be16(udp + UDP_CHECKSUM, 0);
    if (length) {
        memcpy(udp + UDP_DATA, data, length);
    }
    uint32_t sum = net_checksum_add(0, ip + IPV4_SRC, 2 * IPV4_ADDR_LEN) + IPV4_PROTO_UDP + udp_len;
    uint16_t checksum = net_checksum_finish(net_checksum_add(sum, udp, udp_len));
    write_be16(udp + UDP_CHECKSUM, checksum ? checksum : 0xFFFF);
    packet.length = ETH_HEADER_LEN + IPV4_HEADER_LEN + udp_len;
    if (!net_ethernet_send(n, &packet)) {
        net_tx_deadline_store(n, net_deadline(now, NET_TX_BACKOFF_MS));
        return false;
    }
    net_tx_deadline_store(n, 0);
    /* Advance only after a successful send; the 16-bit field wraps. */
    n->ip_id = id + 1;
    return true;
}
