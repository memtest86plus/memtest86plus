// SPDX-License-Identifier: GPL-2.0-only
#ifndef NET_TEST_RX_H
#define NET_TEST_RX_H

/* Hosted fixtures exercise the receive path unless the test overrides it. */
#ifndef CONFIG_NET_RX
#define CONFIG_NET_RX 1
#endif

#endif
