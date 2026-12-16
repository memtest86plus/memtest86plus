// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) memory controller support: reporting corrected ECC
// errors.
//
// The memory controller corrects single symbol errors without telling the
// CPU. It records that it has done so in a fault isolation register, and
// records the DIMM address of the first error it corrected. Normally those
// are read by the firmware's diagnostics, which run as a service under
// Linux. Nothing else reports them to us, so we read the registers
// ourselves, through the firmware's SCOM register access.
//
// The registers are those of the memory controller in the POWER9 chips that
// have their DDR4 memory attached directly (codename Nimbus), which is what
// the Talos II and Blackbird have. Each chip has eight memory ports, each
// with up to two DIMMs. Other chips have different memory controllers, and
// aren't supported. The register addresses and layouts are from the Hostboot
// firmware's sources.
//
// Reporting an error means clearing its record, which stops the firmware's
// diagnostics from seeing it later. So this is only done if ECC polling has
// been asked for.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "cpuinfo.h"

#include "memctrl.h"
#include "imc/imc.h"

#include "display.h"
#include "error.h"

#include "fdtsetup.h"
#include "opal.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// The register that identifies a chip, and the ID of the chips we support.

#define SCOM_CHIP_ID            0x000F000F
#define CHIP_ID_SHIFT           44
#define CHIP_ID_MASK            0xff
#define CHIP_ID_P9_NIMBUS       0xd1

// The memory ports are in two groups of four.

#define PORTS_PER_GROUP         4
#define PORTS_PER_CHIP          8
#define DIMMS_PER_PORT          2

#define MAX_ECC_PORTS           32

// A port's ECC fault isolation register. Writing to the register after it
// clears the bits that are zero in the value written.

#define SCOM_ECC_FIR(port)      (0x07010A00 + 0x01000000 * ((port) / PORTS_PER_GROUP) + 0x40 * ((port) % PORTS_PER_GROUP))
#define SCOM_ECC_FIR_AND(port)  (SCOM_ECC_FIR(port) + 1)

// The fault bits for errors corrected when memory was read in normal
// operation: a new single symbol error, and one in two symbols. (The
// firmware numbers bits from the most significant, which is bit 0.)

#define ECC_FIR_MAINLINE_NCE    ((uint64_t)1 << (63 - 8))
#define ECC_FIR_MAINLINE_TCE    ((uint64_t)1 << (63 - 9))

#define ECC_FIR_CORRECTED       (ECC_FIR_MAINLINE_NCE | ECC_FIR_MAINLINE_TCE)

// The register that holds the DIMM address of a port's first corrected
// error. Bits 2 to 4 are the rank, of which the top bit selects the DIMM.

#define SCOM_NCE_TRAP(port)     (0x0701236A + 0x01000000 * ((port) / PORTS_PER_GROUP) + 5 * ((port) % PORTS_PER_GROUP))

#define NCE_TRAP_DIMM(value)    (((value) >> 61) & 0x1)

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

typedef struct {
    uint32_t    chip_id;
    uint8_t     chip_index;
    uint8_t     port;
} ecc_port_t;

//------------------------------------------------------------------------------
// Public Variables
//------------------------------------------------------------------------------

imc_info_t imc = {"UNDEF", 0, 0, 0, 0, 0, 0, 0, 0};

ecc_info_t ecc_status = {false, ECC_ERR_NONE, 0, 0, 0, 0};

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static ecc_port_t   ecc_ports[MAX_ECC_PORTS];

static int          num_ecc_ports = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// Adds the memory ports of a chip that we can read the registers of. The
// ports that have no memory attached aren't running, and can't be read.
static void add_chip(uint32_t chip_id, int chip_index)
{
    uint64_t value;
    if (!opal_xscom_read(chip_id, SCOM_CHIP_ID, &value) || ((value >> CHIP_ID_SHIFT) & CHIP_ID_MASK) != CHIP_ID_P9_NIMBUS) {
        return;
    }
    for (int port = 0; port < PORTS_PER_CHIP && num_ecc_ports < MAX_ECC_PORTS; port++) {
        // A register that isn't there can also read as all ones.
        if (opal_xscom_read(chip_id, SCOM_ECC_FIR(port), &value) && value != ~(uint64_t)0) {
            ecc_ports[num_ecc_ports].chip_id    = chip_id;
            ecc_ports[num_ecc_ports].chip_index = chip_index;
            ecc_ports[num_ecc_ports].port       = port;
            num_ecc_ports++;
        }
    }
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void memctrl_init(void)
{
    ecc_status.ecc_enabled = false;

    num_ecc_ports = 0;

    if (!enable_ecc_polling) {
        return;
    }

    // The chips are the ones the CPUs belong to.
    int num_chips = 0;
    for (int i = 0; i < fdt_platform.num_cpus && fdt_platform.has_chip_ids; i++) {
        bool seen = false;
        for (int j = 0; j < i; j++) {
            if (fdt_platform.cpu_chip_id[j] == fdt_platform.cpu_chip_id[i]) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            add_chip(fdt_platform.cpu_chip_id[i], num_chips++);
        }
    }

    ecc_status.ecc_enabled = num_ecc_ports > 0;
}

void memctrl_poll_ecc(void)
{
    if (!ecc_status.ecc_enabled) {
        return;
    }

    for (int i = 0; i < num_ecc_ports; i++) {
        const ecc_port_t *ecc_port = &ecc_ports[i];

        uint64_t fir;
        if (!opal_xscom_read(ecc_port->chip_id, SCOM_ECC_FIR(ecc_port->port), &fir) || fir == ~(uint64_t)0
        ||  (fir & ECC_FIR_CORRECTED) == 0) {
            continue;
        }
        uint64_t trap = 0;
        (void)opal_xscom_read(ecc_port->chip_id, SCOM_NCE_TRAP(ecc_port->port), &trap);

        // We don't know how the DIMM address relates to the CPU's address,
        // so all we can report is which DIMM it was. The channel number we
        // report counts the DIMM positions across all the chips.
        ecc_status.type    = ECC_ERR_CORRECTED;
        ecc_status.addr    = 0;
        ecc_status.count   = 1;
        ecc_status.core    = 0;
        ecc_status.channel = (ecc_port->chip_index * PORTS_PER_CHIP + ecc_port->port) * DIMMS_PER_PORT + NCE_TRAP_DIMM(trap);

        ecc_error();

        // Clear the record, so that we see the next error.
        (void)opal_xscom_write(ecc_port->chip_id, SCOM_ECC_FIR_AND(ecc_port->port), ~(fir & ECC_FIR_CORRECTED));

        ecc_status.type    = ECC_ERR_NONE;
        ecc_status.addr    = 0;
        ecc_status.count   = 0;
        ecc_status.core    = 0;
        ecc_status.channel = 0;
    }
}
