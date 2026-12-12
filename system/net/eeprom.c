// SPDX-License-Identifier: GPL-2.0-only
// Read-only 93C46/93C56 three-wire read sequence. The bit mapping and register
// usage follow iPXE's legacy rtl8139.c bit-banger (Cfg9346, EE_CS/EE_SK/EE_DI/
// EE_DO), now superseded upstream by spi_bit.c/threewire.c; the waveform
// follows the 93C46/93C56 datasheet.

/* memtest86+ adaptation: read-only 93C46/93C56 helper extracted from the iPXE Realtek driver. */
#include "eeprom.h"
#include "io.h"
#include "../../lib/unistd.h"

/* RTL8139 Cfg9346 pins: EEM selects the EEPROM interface. */
#define EEPROM_EEM 0x80
#define EEPROM_CS  0x08
#define EEPROM_SK  0x04
#define EEPROM_DI  0x02
#define EEPROM_DO  0x01
/* 93C46/93C56 READ opcode (start bit plus 10b). */
#define EEPROM_OP_READ 6
/* Half-period of the bit-banged EEPROM clock. */
#define EEPROM_HALF_PERIOD_US 2

/* memtest86+ adaptation: read-only bit-banged EEPROM helper. */
bool net_eeprom_93_read(uintptr_t control, unsigned bits, unsigned word, uint16_t *value)
{
    if (!value || (bits != 6 && bits != 8) || word >= (1u << bits)) {
        return false;
    }
    uint8_t pins = EEPROM_EEM | EEPROM_CS;
    unsigned command = ((unsigned)EEPROM_OP_READ << bits) | word; /* Start bit, READ opcode, address. */
    net_write8(control, pins);
    usleep(EEPROM_HALF_PERIOD_US);
    for (int bit = bits + 2; bit >= 0; bit--) {
        uint8_t data = pins | ((command & (1u << bit)) ? EEPROM_DI : 0);
        net_write8(control, data);
        usleep(EEPROM_HALF_PERIOD_US);
        net_write8(control, data | EEPROM_SK);
        usleep(EEPROM_HALF_PERIOD_US);
    }
    uint16_t result = 0;
    for (unsigned bit = 0; bit < 16; bit++) {
        net_write8(control, pins);
        usleep(EEPROM_HALF_PERIOD_US);
        net_write8(control, pins | EEPROM_SK);
        usleep(EEPROM_HALF_PERIOD_US);
        result = (result << 1) | (net_read8(control) & EEPROM_DO);
    }
    /* Match iPXE's realtek_spi_close_bit(): return the 9346CR to normal mode
     * (EEM=0) with CS/SK/DI deasserted. */
    net_write8(control, 0x00);
    *value = result;
    return true;
}
