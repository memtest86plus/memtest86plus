// SPDX-License-Identifier: GPL-2.0-only

#include "udp.h"
#include "arp.h"
#include "ethernet.h"
#include "ipv4.h"
#include "protocol.h"
#include "time.h"
#include "../../lib/string.h"

static inline __attribute__((always_inline))
bool net_udp_ready(net_interface_t *n, bool count_link_drop, uint64_t *now_out)
{
    if (net_interface_state(n) != NET_RUNNING || n->stopping) {
        return false;
    }
    if (!net_interface_link_up(n)) {
        if (count_link_drop) {
            net_counter_increment(&n->link_drops);
        }
        return false;
    }
    uint64_t now = net_now();
    if (now_out) {
        *now_out = now;
    }
    return !net_interface_tx_gated(n, now);
}

bool net_udp_frame_begin(net_interface_t *n, net_udp_frame_t *frame)
{
    if (!n || !frame) {
        return false;
    }
    uint64_t now;
    if (!net_udp_ready(n, true, &now)) {
        return false;
    }
    if (!net_arp_resolve(n, now)) {
        net_counter_increment(&n->arp_misses);
        return false;
    }
    frame->now = now;
    frame->id = n->ip_id;
    net_ethernet_header(n, frame->packet, n->neighbor, ETH_TYPE_IPV4);
    return true;
}

bool net_udp_frame_send(net_interface_t *n, net_udp_frame_t *frame, size_t length)
{
    /* Revalidate the interface in case state, stopping or link changed
     * between frame preparation and transmit. */
    if (!n || !frame || length > NET_PAYLOAD_MAX || !net_udp_ready(n, false, NULL)) {
        return false;
    }
    /* UDP datagram (RFC 768): source/destination ports, length, and a
     * checksum over the IPv4 pseudo-header (source/destination address,
     * zero, protocol 17, UDP length) followed by the UDP header and data.
     * A computed checksum of zero is transmitted as 0xFFFF. */
    uint8_t *ip = frame->packet + ETH_HEADER_LEN, *udp = ip + IPV4_HEADER_LEN;
    uint16_t udp_len = (uint16_t)(UDP_HEADER_LEN + length);
    net_ipv4_header(ip, udp_len, frame->id, n->target.source_ip, n->target.destination_ip);
    write_be16(udp + UDP_SPORT, n->target.source_port);
    write_be16(udp + UDP_DPORT, n->target.destination_port);
    write_be16(udp + UDP_LEN, udp_len);
    write_be16(udp + UDP_CHECKSUM, 0);
    /* The pseudo-header is fixed to UDP (17). */
    uint32_t sum = net_checksum_add(0, ip + IPV4_SRC, 2 * IPV4_ADDR_LEN) + IPV4_PROTO_UDP + udp_len;
    uint16_t checksum = net_checksum_finish(net_checksum_add(sum, udp, udp_len));
    write_be16(udp + UDP_CHECKSUM, checksum ? checksum : 0xFFFF);
    if (!net_ethernet_send(n, frame->packet, ETH_HEADER_LEN + IPV4_HEADER_LEN + udp_len)) {
        /* A full TX ring clears on the next poll; only genuine transmit
         * failures warrant the longer backoff. */
        net_tx_deadline_store(n, n->tx_busy ? 0 : net_deadline(frame->now, NET_TX_BACKOFF_MS));
        return false;
    }
    net_tx_deadline_store(n, 0);
    /* Advance only after a successful send; the 16-bit field wraps. */
    n->ip_id = frame->id + 1;
    return true;
}

bool net_udp_send(net_interface_t *n, const void *data, size_t length)
{
    if (!n || length > NET_PAYLOAD_MAX || (!data && length)) {
        return false;
    }
    net_udp_frame_t *frame = net_interface_udp_frame(n);
    if (!frame || !net_udp_frame_begin(n, frame)) {
        return false;
    }
    if (length) {
        memcpy(frame->packet + NET_UDP_PAYLOAD_OFFSET, data, length);
    }
    return net_udp_frame_send(n, frame, length);
}
