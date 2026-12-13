// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "ethernet.h"
#include "udp.h"
#include "arp.h"
#include "ipv4.h"
#include "net_internal.h"
#include <stdio.h>
#include <string.h>
static uint64_t now;
static net_packet_t sent;
static size_t sent_length;
static unsigned sends;
static bool tx_fail, tx_busy_fail;

typedef struct {
    uint64_t pad;
    net_udp_frame_t frame;
} test_scratch_t;
static test_scratch_t n_scratch, b_scratch, s_scratch;

static void attach_scratch(net_interface_t *n, test_scratch_t *scratch)
{
    n->arena.cpu = (uintptr_t)scratch;
    n->arena.size = sizeof(*scratch);
    n->frame_offset = (uint32_t)((uintptr_t)&scratch->frame - (uintptr_t)scratch);
}
uint64_t net_now(void)
{
    return now;
}
bool net_driver_transmit(net_interface_t *n, const void *frame, size_t length)
{
    (void)n;
    if (tx_fail) {
        if (tx_busy_fail) {
            n->tx_busy = true;
        }
        return false;
    }
    memcpy(sent, frame, length);
    sent_length = length;
    sends++;
    return true;
}
/* Independent bytewise Internet checksum oracle. */
static unsigned checksum(const uint8_t *b, size_t length, unsigned sum)
{
    for (size_t i = 0; i < length; i++) {
        sum += (unsigned)b[i] << ((i & 1) ? 0 : 8);
    }
    while (sum > 65535) {
        sum = (sum & 65535) + (sum >> 16);
    }
    return (sum ^ 65535) & 65535;
}
int main(void)
{
    net_interface_t p = {0};
    now = 0;
    assert(net_interface_rx_poll_due(&p, now));
    assert(!net_interface_rx_poll_due(&p, now));
    now += NET_RX_POLL_MS;
    assert(net_interface_rx_poll_due(&p, now));

    net_interface_t n = {.target = {.source_ip = 0xc0000201,
                                    .destination_ip = 0xc0000202,
                                    .source_port = 6665,
                                    .destination_port = 6666},
                         .mac = {2, 1, 2, 3, 4, 5},
                         .state = NET_RUNNING};
    attach_scratch(&n, &n_scratch);
    assert(!net_udp_send(&n, "x", 1));
    assert(!sends && !n.arp_misses && n.link_drops == 1);
    n.link_up = true;
    assert(!net_udp_send(&n, "x", 1));
    assert(sends == 1 && sent_length == 60 && n.arp_misses == 1);
    assert(read_be16(sent + 12) == 0x0806 && read_be32(sent + 38) == 0xc0000202);
    for (unsigned i = 42; i < 60; i++) {
        assert(sent[i] == 0);
    }
    const uint8_t mac[] = {2, 6, 7, 8, 9, 10};
    uint8_t reply[60];
    memcpy(reply, sent, 60);
    memcpy(reply, n.mac, 6);
    memcpy(reply + 6, mac, 6);
    write_be16(reply + 20, 2);
    memcpy(reply + 22, mac, 6);
    write_be32(reply + 28, 0xc0000202);
    memcpy(reply + 32, n.mac, 6);
    write_be32(reply + 38, 0xc0000201);
    unsigned drops = n.rx_drops;
    uint8_t oversize[NET_RX_FRAME_MAX + 1];
    memset(oversize, 0, sizeof oversize);
    memcpy(oversize, reply, sizeof reply);
    oversize[18] = 6;
    net_ethernet_receive(&n, oversize, NET_RX_FRAME_MAX + 1);
    assert(!n.neighbor_valid && n.rx_drops == drops + 1);
    reply[18] = 5;
    net_ethernet_receive(&n, reply, sizeof reply);
    assert(!n.neighbor_valid);
    reply[18] = 6;
    net_ethernet_receive(&n, reply, sizeof reply);
    assert(n.neighbor_valid);
    assert(net_tx_deadline_load(&n) == 0);

    /* An ARP request for our address is answered to the sender. */
    uint8_t arp_request[60];
    memcpy(arp_request, reply, sizeof arp_request);
    write_be16(arp_request + 20, 1);          /* request */
    write_be32(arp_request + 28, 0xc0000202); /* sender = neighbour */
    write_be32(arp_request + 38, 0xc0000201); /* target = us */
    memset(arp_request + 32, 0, 6);           /* target MAC unknown */
    unsigned sends_before_reply = sends;
    net_ethernet_receive(&n, arp_request, sizeof arp_request);
    assert(sends == sends_before_reply + 1);
    assert(read_be16(sent + 20) == 2);
    assert(!memcmp(sent + 22, n.mac, 6));
    assert(read_be32(sent + 28) == 0xc0000201);
    assert(!memcmp(sent + 32, mac, 6));
    assert(read_be32(sent + 38) == 0xc0000202);
    assert(n.neighbor_max - n.neighbor_expires == 240000);

    /* ARP replies are rate-limited per interface and defer to TX backoff. */
    net_interface_t r = {
        .target = {.source_ip = 0xc0000201,
                   .destination_ip = 0xc0000202,
                   .source_port = 6665,
                   .destination_port = 6666},
        .mac = {2, 1, 2, 3, 4, 5},
        .state = NET_RUNNING,
        .link_up = true,
    };
    now = 0;
    unsigned r_sends = sends;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 1);
    unsigned r_drops = r.arp_reply_drops;
    for (unsigned i = 0; i < 3; i++) {
        net_ethernet_receive(&r, arp_request, sizeof arp_request);
    }
    assert(sends == r_sends + 1 && r.arp_reply_drops == r_drops + 3);

    now = NET_ARP_REPLY_MS;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 2);

    /* A pending TX backoff suppresses the reply without consuming its slot. */
    now += NET_ARP_REPLY_MS;
    net_tx_deadline_store(&r, now + 500);
    unsigned r_drops_before_backoff = r.arp_reply_drops;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 2 && r.arp_reply_drops == r_drops_before_backoff + 1);
    net_tx_deadline_store(&r, 0);
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 3);

    /* A queue-busy reply failure leaves the reply slot available. */
    now += NET_ARP_REPLY_MS;
    unsigned r_tx_errors = r.tx_errors;
    tx_fail = true;
    tx_busy_fail = true;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 3 && r.tx_errors == r_tx_errors && r.tx_busy);
    tx_fail = false;
    tx_busy_fail = false;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 4 && !r.tx_busy);

    /* A genuine failed reply consumes the slot and is counted once. */
    now += NET_ARP_REPLY_MS;
    r_tx_errors = r.tx_errors;
    tx_fail = true;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 4 && r.tx_errors == r_tx_errors + 1);
    tx_fail = false;
    unsigned r_drops_before_failure = r.arp_reply_drops;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 4 && r.arp_reply_drops == r_drops_before_failure + 1);
    now += NET_ARP_REPLY_MS;
    net_ethernet_receive(&r, arp_request, sizeof arp_request);
    assert(sends == r_sends + 5);
    now = 0;

    /* A link-up reset clears arp_retries; the reply is still ours. */
    n.neighbor_valid = false;
    n.arp_retries = 0;
    net_ethernet_receive(&n, reply, sizeof reply);
    assert(n.neighbor_valid);

    /* Frames that cannot reach the ARP path are counted, not silent. */
    uint8_t junk[60];
    memcpy(junk, reply, sizeof junk);
    net_ethernet_receive(&n, junk, 41); /* short */
    assert(n.rx_drops == drops + 3);
    memcpy(junk, reply, sizeof junk);
    memcpy(junk, mac, 6); /* foreign destination */
    net_ethernet_receive(&n, junk, sizeof junk);
    assert(n.rx_drops == drops + 4);
    memcpy(junk, reply, sizeof junk);
    write_be16(junk + 12, 0x0800); /* not ARP */
    net_ethernet_receive(&n, junk, sizeof junk);
    assert(n.rx_drops == drops + 4 && n.rx_other == 1);
    memcpy(junk, reply, sizeof junk);
    memcpy(junk + 6, n.mac, 6); /* reflected from us */
    net_ethernet_receive(&n, junk, sizeof junk);
    assert(n.rx_drops == drops + 5);

    /* Non-ARP frames skip source validation after the destination check. */
    unsigned fast_drops = n.rx_drops;
    unsigned fast_other = n.rx_other;
    memcpy(junk, reply, sizeof junk);
    write_be16(junk + 12, 0x0800);
    memcpy(junk + 6, n.mac, 6); /* reflected source is irrelevant here */
    net_ethernet_receive(&n, junk, sizeof junk);
    assert(n.rx_drops == fast_drops && n.rx_other == fast_other + 1);
    memcpy(junk, reply, sizeof junk);
    write_be16(junk + 12, 0x0800);
    memcpy(junk, mac, 6); /* foreign destination */
    net_ethernet_receive(&n, junk, sizeof junk);
    assert(n.rx_drops == fast_drops + 1 && n.rx_other == fast_other + 1);

    assert(net_udp_send(&n, "abc", 3));
    const uint8_t *ip = sent + 14, *udp = ip + 20;
    assert(sent_length == 60 && !memcmp(sent, mac, 6));
    assert(ip[1] == 0 && ip[8] == 64 && read_be16(ip + 6) == 0x4000 && read_be16(ip + 2) == 31);
    assert(checksum(ip, 20, 0) == 0);
    unsigned pseudo = checksum(ip + 12, 8, 0) ^ 65535;
    assert(checksum(udp, 11, pseudo + 17 + 11) == 0);
    assert(read_be16(udp) == 6665 && read_be16(udp + 2) == 6666 && !memcmp(udp + 8, "abc", 3));

    /* The IPv4 identification wraps from 0xffff to zero. */
    n.ip_id = 0xffff;
    assert(net_udp_send(&n, "w", 1));
    assert(read_be16(ip + 4) == 0xffff);
    assert(n.ip_id == 0);

    /* A zero-length datagram is valid and must not pass NULL to memcpy. */
    assert(net_udp_send(&n, NULL, 0));
    ip = sent + 14;
    udp = ip + 20;
    assert(sent_length == 60 && read_be16(ip + 2) == 28 && read_be16(udp + 4) == 8);
    assert(checksum(ip, 20, 0) == 0);

    /* A prepared frame is not sent if state, stopping or link changed. */
    net_udp_frame_t frame;
    assert(net_udp_frame_begin(&n, &frame));
    n.link_up = false;
    unsigned frame_sends = sends;
    assert(!net_udp_frame_send(&n, &frame, 0) && sends == frame_sends);
    n.link_up = true;
    assert(net_udp_frame_begin(&n, &frame));
    n.stopping = true;
    assert(!net_udp_frame_send(&n, &frame, 0) && sends == frame_sends);
    n.stopping = false;
    assert(net_udp_frame_begin(&n, &frame));
    net_tx_deadline_store(&n, now + 100);
    assert(!net_udp_frame_send(&n, &frame, 0) && sends == frame_sends);
    net_tx_deadline_store(&n, 0);

    /* A neighbour ARP for another host refreshes its cached MAC. */
    uint8_t other[60];
    static const uint8_t moved[] = {2, 11, 12, 13, 14, 15};
    memcpy(other, reply, sizeof other);
    memcpy(other + 6, moved, 6);
    memcpy(other + 22, moved, 6);
    write_be16(other + 20, 1);
    write_be32(other + 28, 0xc0000202); /* sender = neighbour */
    write_be32(other + 38, 0xc00002fd); /* target = another host */
    net_ethernet_receive(&n, other, sizeof other);
    assert(n.neighbor_valid && !memcmp(n.neighbor, moved, 6));

    /* A host using our address is detected even when it asks about
     * another host. */
    unsigned duplicates = n.duplicate_ip;
    write_be32(other + 28, 0xc0000201);
    net_ethernet_receive(&n, other, sizeof other);
    assert(n.duplicate_ip == duplicates + 1);

    /* A malformed ARP opcode is counted as an RX validation drop. */
    uint8_t malformed[60];
    memcpy(malformed, reply, sizeof malformed);
    write_be16(malformed + 20, 3);
    unsigned arp_drops = n.rx_drops;
    net_ethernet_receive(&n, malformed, sizeof malformed);
    assert(n.rx_drops == arp_drops + 1);

    /* Transmit failures are counted separately from unresolved neighbors. */
    unsigned sends_before_tx = sends;
    uint16_t id_before = n.ip_id;
    tx_fail = true;
    assert(!net_udp_send(&n, "t", 1));
    assert(sends == sends_before_tx && n.tx_errors == 1 && n.arp_misses == 1 && n.ip_id == id_before);
    tx_fail = false;
    assert(!net_udp_send(&n, reply, 513));
    assert(n.tx_errors == 1);

    /* A pending TX backoff suppresses a link-up announcement. */
    assert(net_send_blocked(&n, now));
    assert(!net_arp_announce(&n, now) && sends == sends_before_tx);
    net_tx_deadline_store(&n, 0);

    /* A link-up announcement is a gratuitous request for our own address. */
    static const uint8_t broadcast[6] = {255, 255, 255, 255, 255, 255};
    unsigned sends_before_announce = sends;
    assert(net_arp_announce(&n, now));
    assert(sends == sends_before_announce + 1 && sent_length == 60);
    assert(!memcmp(sent, broadcast, 6));
    assert(read_be16(sent + 12) == 0x0806 && read_be16(sent + 20) == 1);
    assert(!memcmp(sent + 22, n.mac, 6));
    assert(read_be32(sent + 28) == 0xc0000201 && read_be32(sent + 38) == 0xc0000201);
    for (unsigned i = 32; i < 38; i++) {
        assert(!sent[i]);
    }
    n.link_up = false;
    assert(!net_arp_announce(&n, now) && sends == sends_before_announce + 1);
    n.link_up = true;

    /* ARP transmit failures are counted like any other Ethernet failure. */
    tx_fail = true;
    unsigned announce_errors = n.tx_errors;
    assert(!net_arp_announce(&n, now) && n.tx_errors == announce_errors + 1);
    tx_fail = false;

    /* Using a valid entry refreshes it, so a long quiet test does not
     * force a re-resolve for the first record afterwards. */
    now = 50000;
    assert(net_udp_send(&n, "r", 1));
    assert(n.ip_id == (uint16_t)(id_before + 1));
    unsigned sends_before = sends;
    now = 100000;
    assert(net_udp_send(&n, "r", 1));
    assert(sends == sends_before + 1);

    /* The hard maximum forces revalidation even under continuous use. */
    for (now = 150000; now <= 290000; now += 50000) {
        assert(net_udp_send(&n, "r", 1));
    }
    now = 300001;
    sends_before = sends;
    assert(!net_udp_send(&n, "r", 1));
    assert(sends == sends_before + 1); /* ARP request */

    n.target.gateway_ip = 0xc00002fe;
    now = 302001;
    assert(!net_udp_send(&n, "x", 1));
    assert(read_be32(sent + 38) == 0xc00002fe);
    for (unsigned i = 1; i < 8; i++) {
        now += 1000;
        net_arp_resolve(&n, now);
    }
    assert(!n.neighbor_valid && n.arp_deadline > now);

    /* A request claiming our source address signals a duplicate IP. */
    uint8_t request[60];
    memcpy(request, reply, sizeof request);
    write_be16(request + 20, 1);          /* ARP request */
    write_be32(request + 28, 0xc0000201); /* sender IP = our source */
    write_be32(request + 38, 0xc0000201); /* target IP = our source */
    unsigned duplicate_sends = sends;
    n.duplicate_ip = UINT32_MAX - 1;
    net_ethernet_receive(&n, request, sizeof request);
    assert(sends == duplicate_sends && n.duplicate_ip == UINT32_MAX);
    net_ethernet_receive(&n, request, sizeof request);
    assert(sends == duplicate_sends && n.duplicate_ip == UINT32_MAX);

    /* A probe from 0.0.0.0 must not draw a reply or update the cache. */
    uint8_t probe[60];
    memcpy(probe, request, sizeof probe);
    write_be32(probe + 28, 0);
    unsigned sends_before_probe = sends;
    n.duplicate_ip = 0;
    net_ethernet_receive(&n, probe, sizeof probe);
    assert(sends == sends_before_probe && !n.duplicate_ip && n.rx_drops == arp_drops + 1);

    /* A sender claiming a multicast/reserved address is not a peer. */
    uint8_t invalid_sender[60];
    memcpy(invalid_sender, request, sizeof invalid_sender);
    write_be16(invalid_sender + 20, 1);
    write_be32(invalid_sender + 28, 0xe0010203); /* 224.1.2.3 */
    write_be32(invalid_sender + 38, 0xc0000201);
    unsigned sends_before_invalid = sends;
    unsigned drops_before_invalid = n.rx_drops;
    n.neighbor_valid = false;
    net_ethernet_receive(&n, invalid_sender, sizeof invalid_sender);
    assert(sends == sends_before_invalid && !n.neighbor_valid &&
           n.rx_drops == drops_before_invalid + 1);

    /* A queue-busy ARP request does not consume the retry interval. */
    net_interface_t ab = {
        .target = {.source_ip = 0xc0000201,
                   .destination_ip = 0xc0000202,
                   .source_port = 6665,
                   .destination_port = 6666},
        .mac = {2, 1, 2, 3, 4, 5},
        .state = NET_RUNNING,
        .link_up = true,
    };
    now = 0;
    tx_fail = true;
    tx_busy_fail = true;
    unsigned ab_sends = sends;
    unsigned ab_errors = ab.tx_errors;
    assert(!net_arp_resolve(&ab, now));
    assert(sends == ab_sends && ab.tx_errors == ab_errors &&
           ab.arp_deadline == 0 && ab.arp_retries == 0 && ab.tx_busy);
    tx_fail = false;
    tx_busy_fail = false;
    assert(!net_arp_resolve(&ab, now));
    assert(sends == ab_sends + 1 && ab.arp_deadline == now + NET_ARP_RETRY_MS &&
           ab.arp_retries == 1 && !ab.tx_busy);

    /* A genuine ARP request failure consumes the retry interval. */
    net_interface_t ag = ab;
    ab = (net_interface_t){0};
    ag.arp_deadline = 0;
    ag.arp_retries = 0;
    now = 0;
    tx_fail = true;
    unsigned ag_sends = sends;
    unsigned ag_errors = ag.tx_errors;
    assert(!net_arp_resolve(&ag, now));
    assert(sends == ag_sends && ag.tx_errors == ag_errors + 1 &&
           ag.arp_deadline == now + NET_ARP_RETRY_MS && ag.arp_retries == 0 &&
           !ag.tx_busy);
    tx_fail = false;
    assert(!net_arp_resolve(&ag, now) && sends == ag_sends);
    now = ag.arp_deadline;
    assert(!net_arp_resolve(&ag, now) && sends == ag_sends + 1 &&
           ag.arp_retries == 1);
    now = 0;

    /* Unresolved ARP and failed transmits both defer the next send. */
    net_interface_t b = {
        .target = {.source_ip = 0xc0000201,
                   .destination_ip = 0xc0000202,
                   .source_port = 6665,
                   .destination_port = 6666},
        .mac = {2, 1, 2, 3, 4, 5},
        .state = NET_RUNNING,
        .link_up = true,
    };
    attach_scratch(&b, &b_scratch);
    now = 0;
    unsigned b_sends = sends;
    assert(!net_udp_send(&b, "b", 1));
    assert(sends == b_sends + 1 && b.arp_misses == 1 && net_send_blocked(&b, now));
    assert(!net_udp_send(&b, "b", 1));
    assert(sends == b_sends + 1 && b.arp_misses == 1);
    now = net_send_blocked_until(&b);
    assert(!net_udp_send(&b, "b", 1));
    assert(sends == b_sends + 2 && b.arp_misses == 2);

    memcpy(b.neighbor, mac, 6);
    b.neighbor_valid = true;
    b.neighbor_expires = now + NET_NEIGHBOR_LIFETIME_MS;
    b.neighbor_max = now + NET_NEIGHBOR_MAX_MS;
    net_tx_deadline_store(&b, 0);
    now += 1000;
    unsigned b_tx_sends = sends;
    tx_fail = true;
    assert(!net_udp_send(&b, "b", 1));
    assert(sends == b_tx_sends && b.tx_errors == 1 && net_tx_deadline_load(&b) > now);
    tx_fail = false;
    assert(!net_udp_send(&b, "b", 1));
    assert(sends == b_tx_sends && b.tx_errors == 1);
    now = net_tx_deadline_load(&b);
    assert(net_udp_send(&b, "b", 1));
    assert(sends == b_tx_sends + 1 && net_tx_deadline_load(&b) == 0);

    /* A full TX ring is transient: retry next poll without error/backoff. */
    unsigned b_busy_errors = b.tx_errors;
    tx_fail = true;
    tx_busy_fail = true;
    now += 1;
    assert(!net_udp_send(&b, "b", 1));
    assert(sends == b_tx_sends + 1 && b.tx_errors == b_busy_errors &&
           net_tx_deadline_load(&b) == 0 && b.tx_busy);
    tx_fail = false;
    tx_busy_fail = false;
    assert(net_udp_send(&b, "b", 1));
    assert(sends == b_tx_sends + 2 && !b.tx_busy && net_tx_deadline_load(&b) == 0);

    /* A configured static neighbour bypasses ARP and is never learned over. */
    net_interface_t s = {
        .target = {.source_ip = 0xc0000201,
                   .destination_ip = 0xc0000202,
                   .source_port = 6665,
                   .destination_port = 6666,
                   .neighbor_static = true,
                   .neighbor_mac = {2, 0, 0, 0, 0, 1}},
        .mac = {2, 1, 2, 3, 4, 5},
        .state = NET_RUNNING,
        .link_up = true,
    };
    attach_scratch(&s, &s_scratch);
    memcpy(s.neighbor, s.target.neighbor_mac, MAC_ADDR_LEN);
    s.neighbor_valid = true;
    s.neighbor_expires = UINT64_MAX;
    s.neighbor_max = UINT64_MAX;
    unsigned static_sends = sends;
    now = 0;
    assert(net_arp_resolve(&s, now));
    assert(net_udp_send(&s, "s", 1));
    assert(sends == static_sends + 1);
    assert(!memcmp(sent, s.target.neighbor_mac, MAC_ADDR_LEN));
    assert(read_be16(sent + 12) == 0x0800);
    unsigned static_announce_sends = sends;
    assert(net_arp_announce(&s, now) && sends == static_announce_sends);

    uint8_t static_reply[60];
    memcpy(static_reply, reply, sizeof static_reply);
    memcpy(static_reply + 6, moved, 6);
    memcpy(static_reply + 22, moved, 6);
    write_be16(static_reply + 20, 2);
    write_be32(static_reply + 28, 0xc0000202);
    write_be32(static_reply + 38, 0xc0000201);
    /* The receive path is bypassed entirely for a static neighbour. */
    unsigned static_drops = s.rx_drops;
    net_ethernet_receive(&s, static_reply, sizeof static_reply);
    assert(s.rx_drops == static_drops + 1);
    assert(!memcmp(s.neighbor, s.target.neighbor_mac, MAC_ADDR_LEN));

    /* A configured MAC never answers an ARP request for our address. */
    uint8_t static_request[60];
    memcpy(static_request, static_reply, sizeof static_request);
    write_be16(static_request + 20, 1);
    write_be32(static_request + 28, 0xc0000202);
    write_be32(static_request + 38, 0xc0000201);
    memset(static_request + 32, 0, 6);
    unsigned static_request_sends = sends;
    unsigned static_request_drops = s.rx_drops;
    net_ethernet_receive(&s, static_request, sizeof static_request);
    assert(sends == static_request_sends && s.rx_drops == static_request_drops + 1);

    /* Link-up clears the reply limiter. */
    s.arp_reply_deadline = 123;
    net_link_up_reset(&s);
    assert(s.arp_reply_deadline == 0);

    puts("Packets: Ethernet padding, independent IPv4/odd UDP checksums, ARP validation, duplicate address, "
         "gateway, expiry/retries, static neighbours and send backoff passed");
}
