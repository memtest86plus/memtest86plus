// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_CONSOLE_H
#define NET_CONSOLE_H

#include "core.h"

void net_console_dirty(net_interface_t *interface, int first_row, int first_col, int last_row, int last_col);
void net_console_service(net_interface_t *interface, uint64_t now);
bool net_console_pending(net_interface_t *interface);

#endif
