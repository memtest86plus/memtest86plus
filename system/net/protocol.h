// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_PROTOCOL_H
#define NET_PROTOCOL_H

#include "net_internal.h"

/* Ethernet header, IEEE 802.3. */
#define ETH_HEADER_LEN 14
#define ETH_MIN_FRAME_LEN 60
#define ETH_TYPE_IPV4 0x0800
#define ETH_TYPE_ARP 0x0806
enum {
    ETH_DST = 0,   /* destination MAC */
    ETH_SRC = 6,   /* source MAC */
    ETH_TYPE = 12, /* EtherType */
};

/* ARP packet, RFC 826. */
#define ARP_HEADER_LEN 28
#define ARP_PACKET_LEN (ETH_HEADER_LEN + ARP_HEADER_LEN)
#define ARP_HTYPE_ETHERNET 1
#define ARP_OP_REQUEST 1
#define ARP_OP_REPLY 2
enum {
    ARP_HTYPE = 0, /* hardware type */
    ARP_PTYPE = 2, /* protocol type */
    ARP_HLEN = 4,  /* hardware address length */
    ARP_PLEN = 5,  /* protocol address length */
    ARP_OPER = 6,  /* operation */
    ARP_SHA = 8,   /* sender hardware address */
    ARP_SPA = 14,  /* sender protocol address */
    ARP_THA = 18,  /* target hardware address */
    ARP_TPA = 24,  /* target protocol address */
};

/* IPv4 header, RFC 791, carried over Ethernet per RFC 894. */
#define IPV4_HEADER_LEN 20
#define IPV4_ADDR_LEN 4
#define IPV4_VERSION_IHL 0x45
#define IPV4_FLAG_DF 0x4000
#define IPV4_DEFAULT_TTL 64
#define IPV4_PROTO_UDP 17
enum {
    IPV4_TOS = 1,         /* type of service */
    IPV4_TOTAL_LEN = 2,   /* total length */
    IPV4_ID = 4,          /* identification */
    IPV4_FLAGS = 6,       /* flags and fragment offset */
    IPV4_TTL = 8,         /* time to live */
    IPV4_PROTO = 9,       /* protocol */
    IPV4_CHECKSUM = 10,   /* header checksum */
    IPV4_SRC = 12,        /* source address */
    IPV4_DST = 16,        /* destination address */
};

/* UDP header, RFC 768. */
#define UDP_HEADER_LEN 8
enum {
    UDP_SPORT = 0,    /* source port */
    UDP_DPORT = 2,    /* destination port */
    UDP_LEN = 4,      /* length */
    UDP_CHECKSUM = 6, /* checksum */
    UDP_DATA = 8,     /* payload */
};

_Static_assert(ETH_HEADER_LEN == 14, "Ethernet header size");
_Static_assert(ARP_HEADER_LEN == 28, "ARP header size");
_Static_assert(IPV4_HEADER_LEN == 20, "IPv4 header size");
_Static_assert(UDP_HEADER_LEN == 8, "UDP header size");
_Static_assert(ETH_HEADER_LEN + IPV4_HEADER_LEN + UDP_HEADER_LEN + NET_PAYLOAD_MAX <= NET_FRAME_MAX, "UDP frame fits in the packet buffer");

#endif
