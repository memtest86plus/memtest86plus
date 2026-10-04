// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_CONFIG_H
#define NET_CONFIG_H

#include "net_internal.h"

typedef enum { NET_MODE_LOG, NET_MODE_CONSOLE } net_mode_t;
typedef enum { NET_SELECT_EXACT, NET_SELECT_DEVICE } net_select_t;
typedef struct {
    uint32_t source_ip, destination_ip, gateway_ip;
    uint16_t source_port, destination_port;
    net_select_t select;
    uint8_t neighbor_mac[MAC_ADDR_LEN];
    net_identity_t id;
    uint8_t mode;
    uint8_t select_device;
    uint8_t select_function;
    bool neighbor_static;
} net_target_t;
_Static_assert(sizeof(net_target_t) <= 36, "target configuration stays compact");

typedef struct {
    net_target_t targets[NET_MAX_TARGETS];
    uint8_t count, errors;
    bool list;
} net_config_t;

extern net_config_t configuration;

static inline const net_config_t *net_config_get(void)
{
    return &configuration;
}

void net_config_reset(void);
bool net_config_parse(const char *value, size_t length);
void net_config_invalid(void);

#endif
