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
static bool same_target(const net_target_t *a, const net_target_t *b)
{
    return a->id.bus == b->id.bus && a->id.device == b->id.device &&
           a->id.function == b->id.function &&
           a->source_ip == b->source_ip && a->destination_ip == b->destination_ip &&
           a->gateway_ip == b->gateway_ip && a->source_port == b->source_port &&
           a->destination_port == b->destination_port && a->mode == b->mode &&
           a->select == b->select && a->select_device == b->select_device && a->select_function == b->select_function &&
           a->neighbor_static == b->neighbor_static &&
           !memcmp(a->neighbor_mac, b->neighbor_mac, MAC_ADDR_LEN);
}
int main(void)
{
    unsigned value;
    parse_t p = {"1a", 2, 0};
    assert(parse_uint(&p, 16, 255, 0, &value) && value == 26 && p.position == 2);
    p = (parse_t){"12z", 3, 0};
    assert(parse_uint(&p, 10, 255, 0, &value) && value == 12 && p.position == 2);
    p = (parse_t){"123", 3, 0};
    assert(parse_uint(&p, 10, 255, 2, &value) && value == 12 && p.position == 2);
    p = (parse_t){"256", 3, 0};
    assert(!parse_uint(&p, 10, 255, 0, &value));
    p = (parse_t){"", 0, 0};
    assert(!parse_uint(&p, 10, 255, 0, &value));
    p = (parse_t){"abc", 3, 0};
    assert(parse_literal(&p, "ab") && p.position == 2);
    assert(!parse_literal(&p, "ac"));

    const char *valid = "log,6665@192.168.1.20/pci:0000:03:00.0,6666@192.168.1.10";
    net_config_reset();
    assert(parse(valid));
    const net_config_t *c = net_config_get();
    assert(c->count == 1 && c->targets[0].source_ip == 0xc0a80114 && c->targets[0].source_port == 6665);
    assert(!parse(valid));
    assert(parse("console,1@10.1.2.3/pci:0000:03:00.1,65535@10.1.2.4,10.1.2.1"));
    assert(c->targets[1].gateway_ip == 0x0a010201 && c->targets[1].mode == NET_MODE_CONSOLE);
    assert(parse("list") && c->list);
    net_config_reset();
    assert(parse("l,6665@192.168.1.20/pci:0:3:0.0,6666@192.168.1.10"));
    c = net_config_get();
    net_target_t compact = c->targets[0];
    net_config_reset();
    assert(parse(valid));
    c = net_config_get();
    assert(c->count == 1 && same_target(&compact, &c->targets[0]));
    assert(parse("c,1@10.1.2.3/pci:0000:3:0.1,65535@10.1.2.4,10.1.2.1"));
    c = net_config_get();
    assert(c->count == 2 && c->targets[1].mode == NET_MODE_CONSOLE);
    assert(c->targets[1].gateway_ip == 0x0a010201);
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4,10.1.2.1"));
    c = net_config_get();
    assert(c->count == 1 && c->targets[0].select == NET_SELECT_DEVICE &&
           c->targets[0].select_device == 1 && c->targets[0].select_function == 0);
    assert(c->targets[0].id.bus == 0xff && c->targets[0].id.device == 0xff);
    assert(c->targets[0].id.function == 0xff && c->targets[0].gateway_ip == 0x0a010201);
    assert(!parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4"));
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:d2f3,3@10.1.2.4"));
    c = net_config_get();
    assert(c->targets[0].select == NET_SELECT_DEVICE &&
           c->targets[0].select_device == 2 && c->targets[0].select_function == 3);
    assert(!parse("log,4@10.1.2.5/pci:d2f3,3@10.1.2.6"));
    assert(!parse("log,2@10.1.2.3/pci:d0f0,3@10.1.2.4"));
    assert(!parse("log,2@10.1.2.3/pci:d33f0,3@10.1.2.4"));
    assert(!parse("log,2@10.1.2.3/pci:d1f8,3@10.1.2.4"));
    assert(!parse("log,2@10.1.2.3/pci:d1,3@10.1.2.4"));
    assert(parse("log,2@10.1.2.5/pci:0000:03:00.0,3@10.1.2.4"));
    assert(c->count == 2 && c->targets[1].select == NET_SELECT_EXACT);
    assert(!parse("log,2@10.1.2.3/pci:d1f0/port0,3@10.1.2.4"));
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02:00:00:00:00:01"));
    c = net_config_get();
    assert(c->targets[0].neighbor_static &&
           !memcmp(c->targets[0].neighbor_mac, (const uint8_t[]){2,0,0,0,0,1}, MAC_ADDR_LEN));
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:d1f0,3@10.1.2.5,10.1.2.1@02:00:00:00:00:02"));
    c = net_config_get();
    assert(c->targets[0].neighbor_static &&
           !memcmp(c->targets[0].neighbor_mac, (const uint8_t[]){2,0,0,0,0,2}, MAC_ADDR_LEN));

    /* Eight hexadecimal digits are an alternative IPv4 spelling. */
    net_config_reset();
    assert(parse("log,6665@C0A80114/pci:0:3:0.0,6666@C0A8010A"));
    c = net_config_get();
    net_target_t hex_ip = c->targets[0];
    net_config_reset();
    assert(parse("log,6665@192.168.1.20/pci:0:3:0.0,6666@192.168.1.10"));
    c = net_config_get();
    assert(same_target(&hex_ip, &c->targets[0]));

    /* A colon may follow any complete MAC octet. */
    static const char *const mac_forms[] = {
        "log,2@C0A80103/pci:d1f0,3@C0A80104@02:00:00:00:00:01",
        "log,2@C0A80103/pci:d1f0,3@C0A80104@020000000001",
        "log,2@C0A80103/pci:d1f0,3@C0A80104@02:0000000001",
        "log,2@C0A80103/pci:d1f0,3@C0A80104@0200:00000001",
        "log,2@C0A80103/pci:d1f0,3@C0A80104@020000:000001",
        "log,2@C0A80103/pci:d1f0,3@C0A80104@02000000:0001",
        "log,2@C0A80103/pci:d1f0,3@C0A80104@0200000000:01",
    };
    net_config_reset();
    assert(parse(mac_forms[0]));
    c = net_config_get();
    net_target_t canonical_mac = c->targets[0];
    for (unsigned i = 1; i < sizeof mac_forms / sizeof mac_forms[0]; i++) {
        net_config_reset();
        assert(parse(mac_forms[i]));
        c = net_config_get();
        assert(same_target(&canonical_mac, &c->targets[0]));
    }

    /* Hexadecimal is case-insensitive and also covers the gateway. */
    net_config_reset();
    assert(parse("l,12345@c0a80103/pci:0:3:0.0,12346@c0a80204,c0a80101@020000000002"));
    c = net_config_get();
    assert(c->targets[0].source_ip == 0xc0a80103 &&
           c->targets[0].destination_ip == 0xc0a80204 &&
           c->targets[0].gateway_ip == 0xc0a80101 &&
           c->targets[0].neighbor_static &&
           !memcmp(c->targets[0].neighbor_mac, (const uint8_t[]){2,0,0,0,0,2}, MAC_ADDR_LEN));

    net_config_reset();
    const char *bad[] = {
        "log,0@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4",         "log,65536@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@10.256.2.3/pci:0000:03:00.0,3@10.1.2.4",       "log,2@10.1.2.3/pci:0001:03:00.0,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:03:20.0,3@10.1.2.4",         "log,2@10.1.2.3/pci:0000:03:00.8,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:03:00.0/port0,3@10.1.2.4",   "log,2@10.1.2.3/pci:0000:03:00.0/port1,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:03:00.0/port256,3@10.1.2.4", "log,2@dhcp/pci:0000:03:00.0,3@10.1.2.4",
        "both,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4",        "log,2@0.0.0.0/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:03:00.0,3@224.1.2.4",        "log,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4,",
        "log,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4junk",     "log,2@10.1.2.3/pci:00000:03:00.0,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:003:00.0,3@10.1.2.4",        "log,2@10.1.2.3/pci:0000:03:000.0,3@10.1.2.4",
        "log,2@10.1.2.3/pci:1:3:0.0,3@10.1.2.4",              "log,2@10.1.2.3/pci:0:3:0.8,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.3",         "log,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4,10.1.2.3",
        "log,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4,10.1.2.4",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@00:00:00:00:00:00",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@01:00:00:00:00:01",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02:00:00:00:00",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02:00:00:00:00:00:01",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02:00:00:00:00:01,10.1.2.1",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4,10.1.2.1@02:00:00:00:00:01junk"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        assert(!parse(bad[i]));
    }
    const char *bad_short[] = {
        "log,2@C0A8011/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@C0A801141/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@C0A8011G/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@00000000/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@FFFFFFFF/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@E0000001/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@7F000001/pci:0000:03:00.0,3@10.1.2.4",
        "log,2@10.1.2.3/pci:0000:03:00.0,3@C0A8010",
        "log,2@10.1.2.3/pci:0000:03:00.0,3@C0A8010AA",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02000000001",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@0200000000001",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@2:0:0:0:0:1",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@020000000:001",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@02000000::0001",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@020000000001:",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@000000000000",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@010000000001",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@020000000001,10.1.2.1",
        "log,2@10.1.2.3/pci:d1f0,3@10.1.2.4@020000000001junk",
    };
    for (unsigned i = 0; i < sizeof bad_short / sizeof bad_short[0]; i++) {
        assert(!parse(bad_short[i]));
    }
    net_config_reset();
    assert(parse("log,2@10.1.2.3/pci:0000:03:00.0,3@10.1.2.4"));
    assert(!parse("log,2@10.1.2.3/pci:0000:03:01.0,3@10.1.2.5"));
    size_t final_octet = (size_t)(strrchr(valid, '.') - valid) + 1;
    for (size_t i = 0; i < final_octet; i++) {
        net_config_reset();
        assert(!net_config_parse(valid, i));
    }
    net_config_reset();
    for (unsigned i = 0; i < 4; i++) {
        char s[100];
        snprintf(s, sizeof s, "log,2@10.1.2.%u/pci:0000:03:0%u.0,3@10.1.2.20", i + 10, i);
        assert(parse(s));
    }
    assert(!parse("log,2@10.1.2.3/pci:0000:03:04.0,3@10.1.2.4"));

    /* Four fully compact targets still fit the 255-character limit. */
    const char four[] =
        "nc=l,6665@C0A80114/pci:0:2:0.0,6666@C0A8010A@020000000001 "
        "nc=l,6665@C0A80115/pci:0:3:0.0,6666@C0A8010A@020000000001 "
        "nc=l,6665@C0A80116/pci:0:5:6.0,6666@C0A8010A@020000000001 "
        "nc=l,6665@C0A80117/pci:0:5:7.0,6666@C0A8010A@020000000001";
    assert(strlen(four) <= 255);
    net_config_reset();
    const char *token = four;
    while (*token) {
        const char *end = strchr(token, ' ');
        size_t token_length = end ? (size_t)(end - token) : strlen(token);
        assert(token_length > 3 && !memcmp(token, "nc=", 3));
        assert(net_config_parse(token + 3, token_length - 3));
        token += token_length;
        if (*token == ' ') {
            token++;
        }
    }
    assert(net_config_get()->count == 4);

    /* The exact four-target form with hex addresses and colon-less MACs
     * must also parse in an RX-enabled build. */
    const char user_four[] =
        "nc=l,5@C0A80114/pci:0:2:0.0,12345@C0A8010A@aabbccddeeff "
        "nc=l,5@C0A80115/pci:0:3:0.0,12346@C0A8010A@aabbccddeeff "
        "nc=l,5@C0A80116/pci:0:5:6.0,12347@C0A8010A@aabbccddeeff "
        "nc=l,5@C0A80117/pci:0:5:7.0,12348@C0A8010A@aabbccddeeff";
    assert(strlen(user_four) <= 255);
    net_config_reset();
    token = user_four;
    while (*token) {
        const char *end = strchr(token, ' ');
        size_t token_length = end ? (size_t)(end - token) : strlen(token);
        assert(token_length > 3 && !memcmp(token, "nc=", 3));
        assert(net_config_parse(token + 3, token_length - 3));
        token += token_length;
        if (*token == ' ') {
            token++;
        }
    }
    c = net_config_get();
    assert(c->count == 4);
    static const uint8_t peer_mac[MAC_ADDR_LEN] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    for (unsigned i = 0; i < 4; i++) {
        assert(c->targets[i].source_port == 5);
        assert(c->targets[i].destination_port == 12345 + i);
        assert(c->targets[i].source_ip == 0xc0a80114 + i);
        assert(c->targets[i].destination_ip == 0xc0a8010a);
        assert(c->targets[i].neighbor_static);
        assert(!memcmp(c->targets[i].neighbor_mac, peer_mac, MAC_ADDR_LEN));
    }
    puts("Configuration: short forms, compact aliases, bounds, ports, BDF, device selection, IP overflow, duplicates, four-target limit and the four-target static form passed");
}
