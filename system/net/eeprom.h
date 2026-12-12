// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_EEPROM_H
#define NET_EEPROM_H

/* memtest86+ adaptation: public interface for the extracted EEPROM helper. */
#include <stdbool.h>
#include <stdint.h>

bool net_eeprom_93_read(uintptr_t control, unsigned address_bits, unsigned word, uint16_t *value);

#endif
