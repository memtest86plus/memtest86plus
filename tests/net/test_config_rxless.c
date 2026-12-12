// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "config.h"
#include "../../lib/parse.h"
#include <string.h>
#include <stdio.h>

static bool parse(const char *s)
{
    return net_config_parse(s, strlen(s));
}

int main(void)
{
    net_config_reset();
    assert(!parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4"));
    assert(!parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4,10.1.2.1"));
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02:00:00:00:00:01"));
    const net_config_t *c = net_config_get();
    const uint8_t peer[MAC_ADDR_LEN] = {2, 0, 0, 0, 0, 1};
    assert(c->count == 1 && c->targets[0].neighbor_static &&
           !memcmp(c->targets[0].neighbor_mac, peer, MAC_ADDR_LEN));

    /* The short IPv4 and MAC spellings satisfy the same RX-less rule. */
    net_config_reset();
    assert(!parse("log,2@C0A80103/pci:d1f0,3@C0A80104"));
    net_config_reset();
    assert(parse("log,2@C0A80103/pci:d1f0,3@C0A80104@020000000001"));
    c = net_config_get();
    assert(c->count == 1 && c->targets[0].source_ip == 0xc0a80103 &&
           c->targets[0].destination_ip == 0xc0a80104 &&
           c->targets[0].neighbor_static &&
           !memcmp(c->targets[0].neighbor_mac, peer, MAC_ADDR_LEN));
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.5,10.1.2.1@02:00:00:00:00:02"));
    c = net_config_get();
    const uint8_t gateway[MAC_ADDR_LEN] = {2, 0, 0, 0, 0, 2};
    assert(c->count == 1 && c->targets[0].neighbor_static &&
           !memcmp(c->targets[0].neighbor_mac, gateway, MAC_ADDR_LEN));
    net_config_reset();
    assert(!parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02:00:00:00:00:01,10.1.2.1"));
    assert(parse("list") && net_config_get()->list);
    puts("Configuration: RX-less targets require an explicit next-hop MAC");
}
