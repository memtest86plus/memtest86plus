// SPDX-License-Identifier: GPL-2.0-only

#include "config.h"
#include "pci.h"
#include "../../lib/parse.h"
#include "../../lib/string.h"
#include "ethernet.h"
#include "ipv4.h"
#include "net.h"

#define LIST_OPTION "list"
#define NET_UDP_PORT_MAX 65535u
/* Longest accepted option string, including all trailing fields. */
#define NET_CONFIG_MAX_LEN 160
/* `errors` is uint8_t; saturate instead of wrapping after 255 bad options. */
#define NET_CONFIG_MAX_ERRORS 255

net_config_t configuration;

void net_config_reset(void)
{
    configuration = (net_config_t){0};
}

void net_config_invalid(void)
{
    if (configuration.errors != NET_CONFIG_MAX_ERRORS) {
        configuration.errors++;
    }
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Six octets of exactly two hexadecimal digits.  A colon may follow any
 * complete octet, so fully, partially and unseparated forms are accepted. */
static bool mac_address(parse_t *p, uint8_t mac[MAC_ADDR_LEN])
{
    for (unsigned i = 0; i < MAC_ADDR_LEN; i++) {
        if (p->length - p->position < 2) {
            return false;
        }
        int hi = hex_digit(p->text[p->position]);
        int lo = hex_digit(p->text[p->position + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        mac[i] = (uint8_t)((hi << 4) | lo);
        p->position += 2;
        if (i != MAC_ADDR_LEN - 1 && p->position < p->length &&
            p->text[p->position] == ':') {
            p->position++;
        }
    }
    return net_mac_is_unicast(mac);
}

static bool ipv4_dotted(parse_t *p, uint32_t *ip)
{
    uint32_t result = 0;
    for (unsigned i = 0; i < 4; i++) {
        unsigned octet;
        if (!parse_uint(p, 10, 255, 0, &octet)) {
            return false;
        }
        result = (result << 8) | octet;
        if (i != 3 && !parse_literal(p, ".")) {
            return false;
        }
    }
    *ip = result;
    return true;
}

/* Exactly eight hexadecimal digits give the 32-bit IPv4 address directly,
 * e.g. C0A80114 for 192.168.1.20. */
static bool ipv4_hex(parse_t *p, uint32_t *ip)
{
    if (p->length - p->position < 8) {
        return false;
    }
    uint32_t result = 0;
    for (unsigned i = 0; i < 8; i++) {
        int digit = hex_digit(p->text[p->position + i]);
        if (digit < 0) {
            return false;
        }
        result = (result << 4) | (uint32_t)digit;
    }
    if (p->position + 8 < p->length && hex_digit(p->text[p->position + 8]) >= 0) {
        return false;
    }
    p->position += 8;
    *ip = result;
    return true;
}

static bool port_number(parse_t *p, uint16_t *port)
{
    unsigned value;
    if (!parse_uint(p, 10, NET_UDP_PORT_MAX, 0, &value) || !value) {
        return false;
    }
    *port = value;
    return true;
}

static bool optional_neighbor_mac(parse_t *p, net_target_t *target)
{
    if (p->position < p->length && p->text[p->position] == '@') {
        if (!parse_literal(p, "@") || !mac_address(p, target->neighbor_mac)) {
            return false;
        }
        target->neighbor_static = true;
    }
    return true;
}

static bool ip_address(parse_t *p, uint32_t *ip)
{
    parse_t saved = *p;
    uint32_t result = 0;
    bool parsed = ipv4_hex(p, &result);
    if (!parsed) {
        *p = saved;
        parsed = ipv4_dotted(p, &result);
    }
    /* Reject 0.0.0.0, broadcast, multicast/reserved and loopback. Other 0/8
     * addresses remain accepted for compatibility. */
    if (!parsed || !net_ipv4_unicast(result)) {
        *p = saved;
        return false;
    }
    *ip = result;
    return true;
}

bool net_config_parse(const char *value, size_t length)
{
    if (!value || !length || length > NET_CONFIG_MAX_LEN) {
        goto invalid;
    }
    /* "list" is a whole-value option, not a target. */
    if (length == sizeof(LIST_OPTION) - 1 && !memcmp(value, LIST_OPTION, sizeof(LIST_OPTION) - 1)) {
        configuration.list = true;
        return true;
    }
    if (configuration.count == NET_MAX_TARGETS) {
        goto invalid;
    }
    parse_t p = {value, length, 0};
    net_target_t *target = &configuration.targets[configuration.count];
    *target = (net_target_t){0};
    /* Mode prefix: log|l|console|c, then ','. */
    if (parse_literal(&p, "log,") || parse_literal(&p, "l,")) {
        target->mode = NET_MODE_LOG;
    } else if (parse_literal(&p, "console,") || parse_literal(&p, "c,")) {
        target->mode = NET_MODE_CONSOLE;
    } else {
        goto invalid;
    }
    unsigned n;
    /* source-port@source-ip/pci: */
    if (!port_number(&p, &target->source_port)) {
        goto invalid;
    }
    if (!parse_literal(&p, "@") || !ip_address(&p, &target->source_ip) || !parse_literal(&p, "/pci:")) {
        goto invalid;
    }
    /* pci:d<device>f<function> or pci:DOMAIN:BUS:DEVICE.FUNCTION. */
    if (parse_literal(&p, "d")) {
        if (!parse_uint(&p, 10, NET_MAX_CONTROLLERS, 1, &n) || !n ||
            !parse_literal(&p, "f")) {
            goto invalid;
        }
        target->select = NET_SELECT_DEVICE;
        target->select_device = n;
        if (!parse_uint(&p, 10, NET_PCI_FUNCTION_MAX, 1, &n)) {
            goto invalid;
        }
        target->select_function = n;
        target->id.bus = 0xff;
        target->id.device = 0xff;
        target->id.function = 0xff;
    } else {
        if (!parse_uint(&p, 16, NET_PCI_DOMAIN_MAX, 4, &n) || n || !parse_literal(&p, ":")) {
            goto invalid;
        }
        if (!parse_uint(&p, 16, NET_PCI_BUS_MAX, 2, &n)) {
            goto invalid;
        }
        target->id.bus = n;
        if (!parse_literal(&p, ":") || !parse_uint(&p, 16, NET_PCI_DEVICE_MAX, 2, &n)) {
            goto invalid;
        }
        target->id.device = n;
        if (!parse_literal(&p, ".") || !parse_uint(&p, 16, NET_PCI_FUNCTION_MAX, 1, &n)) {
            goto invalid;
        }
        target->id.function = n;
    }
    /* ,destination-port@destination-ip */
    if (!parse_literal(&p, ",") || !port_number(&p, &target->destination_port)) {
        goto invalid;
    }
    if (!parse_literal(&p, "@") || !ip_address(&p, &target->destination_ip)) {
        goto invalid;
    }
    /* Optional @peer-mac after an on-link destination. */
    if (!optional_neighbor_mac(&p, target)) {
        goto invalid;
    }
    /* Optional ,gateway-ip[@gateway-mac] after the destination. */
    if (p.position < length) {
        if (!parse_literal(&p, ",")) {
            goto invalid;
        }
        /* A MAC before the gateway is a peer MAC, not the next hop. */
        if (target->neighbor_static) {
            goto invalid;
        }
        if (!ip_address(&p, &target->gateway_ip)) {
            goto invalid;
        }
        if (!optional_neighbor_mac(&p, target)) {
            goto invalid;
        }
    }
    if (p.position != length) {
        goto invalid;
    }
#if !CONFIG_NET_RX
    /* Without a receive path there is no ARP, so every target needs an
     * explicit next-hop address. */
    if (!target->neighbor_static) {
        goto invalid;
    }
#endif
    /* A target cannot use its own address as source, destination or gateway. */
    if (target->source_ip == target->destination_ip ||
        (target->gateway_ip && (target->gateway_ip == target->source_ip || target->gateway_ip == target->destination_ip))) {
        goto invalid;
    }
    /* One target per selector and per source address. */
    for (unsigned i = 0; i < configuration.count; i++) {
        const net_target_t *other = &configuration.targets[i];
        if (other->source_ip == target->source_ip) {
            goto invalid;
        }
        if (target->select == NET_SELECT_DEVICE &&
            other->select == NET_SELECT_DEVICE &&
            target->select_device == other->select_device &&
            target->select_function == other->select_function) {
            goto invalid;
        }
        if (target->select == NET_SELECT_EXACT &&
            other->select == NET_SELECT_EXACT &&
            !memcmp(&target->id, &other->id, sizeof target->id)) {
            goto invalid;
        }
    }
    configuration.count++;
    return true;
invalid:
    net_config_invalid();
    return false;
}
