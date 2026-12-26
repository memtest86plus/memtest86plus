// SPDX-License-Identifier: GPL-2.0
#ifndef NETLOG_H
#define NETLOG_H
/**
 * \file
 *
 * Sends the log lines as UDP packets, for the cards supported by netdrv_*.c.
 */

#include <stdbool.h>
#include <stddef.h>

/**
 * Remembers the option's parameters:
 * <own MAC>,<own IP>,<next hop MAC>,<destination IP>,<VLAN>,<tag>
 * MACs, IPs and the VLAN (0 = none) are plain hex digits; the tag precedes every line.
 */
void netlog_configure(const char *params);

/**
 * Finds and starts the network card. Must be called before heap_reserve_runtime().
 */
void netlog_start(void);


bool netlog_is_running(void);

/**
 * Sends one line. Waits at most about 1 ms; without link or free descriptor it is dropped.
 */
void netlog_send(const char *line);

/**
 * Lets the card finish and switches it off.
 */
void netlog_stop(void);

/**
 * Card, link and packet counters for the report.
 */

#endif // NETLOG_H
