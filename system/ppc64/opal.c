// SPDX-License-Identifier: GPL-2.0
//
// Access to the OPAL firmware services on OpenPOWER machines. See opal.h.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "string.h"
#include "unistd.h"

#include "opal.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// OPAL call tokens.

#define OPAL_CONSOLE_WRITE      1
#define OPAL_CONSOLE_READ       2
#define OPAL_CEC_REBOOT         6
#define OPAL_POLL_EVENTS        10
#define OPAL_PCI_CONFIG_READ_BYTE   13
#define OPAL_PCI_CONFIG_READ_HALF   14
#define OPAL_PCI_CONFIG_READ_WORD   15
#define OPAL_PCI_CONFIG_WRITE_BYTE  16
#define OPAL_PCI_CONFIG_WRITE_HALF  17
#define OPAL_PCI_CONFIG_WRITE_WORD  18
#define OPAL_PCI_SET_PE         31
#define OPAL_PCI_SET_PELTV      32
#define OPAL_START_CPU          41
#define OPAL_QUERY_CPU_STATUS   42
#define OPAL_PCI_MAP_DMA_WINDOW 44
#define OPAL_PCI_RESET          49
#define OPAL_PCI_POLL           62
#define OPAL_XSCOM_READ         65
#define OPAL_XSCOM_WRITE        66
#define OPAL_REINIT_CPUS        70
#define OPAL_SENSOR_READ        88

// The terminal number of the OPAL console.

#define OPAL_TERMINAL           0

// Arguments to OPAL_PCI_SET_PE and OPAL_PCI_SET_PELTV.

#define OPAL_PCI_BUS_ANY            0
#define OPAL_IGNORE_RID_DEVICE      0
#define OPAL_IGNORE_RID_FUNCTION    0
#define OPAL_MAP_PE                 1
#define OPAL_ADD_PE_TO_DOMAIN       1

// Arguments to OPAL_PCI_RESET.

#define OPAL_RESET_PCI_FUNDAMENTAL  5
#define OPAL_RESET_PCI_IODA_TABLE   6
#define OPAL_ASSERT_RESET           1

// How many times to poll the firmware for buffer space before giving up on
// (the rest of) a console write.

#define CONSOLE_WRITE_RETRIES   100000

// The longest we wait for the firmware to reset a PCI slot and retrain its
// link.

#define PCI_SLOT_TIMEOUT_MS     30000

//------------------------------------------------------------------------------
// Variables
//------------------------------------------------------------------------------

// These are read by opal_call() in boot/ppc64/startup.S.

uint64_t    opal_base_addr  = 0;
uint64_t    opal_entry_addr = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

// Calls the OPAL function identified by token with up to seven arguments.
// Defined in boot/ppc64/startup.S.
int64_t opal_call(uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3,
                  uint64_t arg4, uint64_t arg5, uint64_t arg6, uint64_t token);

static inline bool opal_available(void)
{
    return opal_entry_addr != 0;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void opal_init(uint64_t base_addr, uint64_t entry_addr)
{
    opal_base_addr  = base_addr;
    opal_entry_addr = entry_addr;
}

void opal_poll_events(void)
{
    if (!opal_available()) return;

    uint64_t events_be = 0;
    (void)opal_call((uintptr_t)&events_be, 0, 0, 0, 0, 0, 0, OPAL_POLL_EVENTS);
}

void opal_console_write_string(const char *str)
{
    if (!opal_available()) return;

    // Once the console has stopped taking output, don't wait for it again
    // on every string we are given, just see if it has started again.
    static bool stalled = false;

    size_t length = strlen(str);
    int retries = stalled ? 1 : CONSOLE_WRITE_RETRIES;
    while (length > 0) {
        // The length is passed, and the number of bytes written returned,
        // by reference in big-endian form.
        uint64_t length_be = __builtin_bswap64(length);
        int64_t status = opal_call(OPAL_TERMINAL, (uintptr_t)&length_be, (uintptr_t)str, 0, 0, 0, 0, OPAL_CONSOLE_WRITE);
        size_t written = 0;
        if (status == OPAL_SUCCESS || status == OPAL_PARTIAL) {
            written = __builtin_bswap64(length_be);
            if (written > length) {
                written = length;
            }
            str    += written;
            length -= written;
        } else if (status != OPAL_BUSY && status != OPAL_BUSY_EVENT) {
            return;
        }
        if (length > 0) {
            if (written > 0) {
                stalled = false;
                retries = CONSOLE_WRITE_RETRIES;
            } else if (--retries == 0) {
                stalled = true;
                return;
            }
            opal_poll_events();
        }
    }
}

int opal_console_read_char(void)
{
    if (!opal_available()) return -1;

    uint8_t  ch = 0;
    uint64_t length_be = __builtin_bswap64(1);
    int64_t  status = opal_call(OPAL_TERMINAL, (uintptr_t)&length_be, (uintptr_t)&ch, 0, 0, 0, 0, OPAL_CONSOLE_READ);
    if (status == OPAL_SUCCESS && length_be != 0) {
        return ch;
    }
    opal_poll_events();
    return -1;
}

int64_t opal_reinit_cpus(uint64_t flags)
{
    if (!opal_available()) return OPAL_PARAMETER;

    return opal_call(flags, 0, 0, 0, 0, 0, 0, OPAL_REINIT_CPUS);
}

int64_t opal_start_cpu(uint64_t hw_id, uint64_t start_addr)
{
    if (!opal_available()) return OPAL_PARAMETER;

    return opal_call(hw_id, start_addr, 0, 0, 0, 0, 0, OPAL_START_CPU);
}

int64_t opal_query_cpu_status(uint64_t hw_id, uint8_t *status)
{
    if (!opal_available()) return OPAL_PARAMETER;

    return opal_call(hw_id, (uintptr_t)status, 0, 0, 0, 0, 0, OPAL_QUERY_CPU_STATUS);
}

uint32_t opal_pci_config_read(uint64_t phb_id, uint32_t bdfn, uint32_t offset, int size)
{
    if (!opal_available()) return 0xFFFFFFFF;

    // The value is returned by reference, in big-endian form.
    switch (size) {
      case 1: {
        uint8_t value = 0xFF;
        int64_t status = opal_call(phb_id, bdfn, offset, (uintptr_t)&value, 0, 0, 0, OPAL_PCI_CONFIG_READ_BYTE);
        return status == OPAL_SUCCESS ? value : 0xFF;
      }
      case 2: {
        uint16_t value = 0xFFFF;
        int64_t status = opal_call(phb_id, bdfn, offset, (uintptr_t)&value, 0, 0, 0, OPAL_PCI_CONFIG_READ_HALF);
        return status == OPAL_SUCCESS ? __builtin_bswap16(value) : 0xFFFF;
      }
      default: {
        uint32_t value = 0xFFFFFFFF;
        int64_t status = opal_call(phb_id, bdfn, offset, (uintptr_t)&value, 0, 0, 0, OPAL_PCI_CONFIG_READ_WORD);
        return status == OPAL_SUCCESS ? __builtin_bswap32(value) : 0xFFFFFFFF;
      }
    }
}

void opal_pci_config_write(uint64_t phb_id, uint32_t bdfn, uint32_t offset, int size, uint32_t value)
{
    if (!opal_available()) return;

    uint64_t token = size == 1 ? OPAL_PCI_CONFIG_WRITE_BYTE
                   : size == 2 ? OPAL_PCI_CONFIG_WRITE_HALF
                   :             OPAL_PCI_CONFIG_WRITE_WORD;
    (void)opal_call(phb_id, bdfn, offset, value, 0, 0, 0, token);
}

bool opal_pci_reset_tables(uint64_t phb_id)
{
    if (!opal_available()) return false;

    return opal_call(phb_id, OPAL_RESET_PCI_IODA_TABLE, OPAL_ASSERT_RESET, 0, 0, 0, 0, OPAL_PCI_RESET) == OPAL_SUCCESS;
}

// Waits for the firmware to finish what it is doing to a PCI slot. A positive
// status is the time to wait, in milliseconds, before asking it to carry on.
// Gives up, returning that status, if that takes too long altogether.
static int64_t wait_for_pci_slot(uint64_t phb_id, int64_t status)
{
    int64_t time_left = PCI_SLOT_TIMEOUT_MS;
    while (status > 0 && time_left > 0) {
        int64_t delay = status < time_left ? status : time_left;
        if (delay > 1000) {
            delay = 1000;
        }
        usleep(1000 * delay);
        time_left -= delay;
        status = opal_call(phb_id, 0, 0, 0, 0, 0, 0, OPAL_PCI_POLL);
    }
    return status;
}

bool opal_pci_reset_slot(uint64_t phb_id)
{
    if (!opal_available()) return false;

    for (int attempt = 0; attempt < 2; attempt++) {
        int64_t status = opal_call(phb_id, OPAL_RESET_PCI_FUNDAMENTAL, OPAL_ASSERT_RESET, 0, 0, 0, 0, OPAL_PCI_RESET);
        if (wait_for_pci_slot(phb_id, status) == OPAL_SUCCESS) {
            return true;
        }
        // The firmware refuses if it was still part way through bringing
        // the slot up when we were started. Let it finish, and try again.
        (void)wait_for_pci_slot(phb_id, 1);
    }
    return false;
}

bool opal_pci_set_pe_all(uint64_t phb_id, uint64_t pe_number)
{
    if (!opal_available()) return false;

    if (opal_call(phb_id, pe_number, 0, OPAL_PCI_BUS_ANY, OPAL_IGNORE_RID_DEVICE, OPAL_IGNORE_RID_FUNCTION,
                  OPAL_MAP_PE, OPAL_PCI_SET_PE) != OPAL_SUCCESS) {
        return false;
    }
    // An error in the group only needs to stop the group itself.
    return opal_call(phb_id, pe_number, pe_number, OPAL_ADD_PE_TO_DOMAIN, 0, 0, 0, OPAL_PCI_SET_PELTV) == OPAL_SUCCESS;
}

bool opal_pci_map_dma_window(uint64_t phb_id, uint64_t pe_number, uint64_t table_addr, uint64_t table_size, uint64_t page_size)
{
    if (!opal_available()) return false;

    // Each group of devices has two windows, selected by bit 59 of the PCI
    // address. We only use the first. The table has a single level.
    uint64_t window_id = pe_number << 1;
    return opal_call(phb_id, pe_number, window_id, 1, table_addr, table_size, page_size, OPAL_PCI_MAP_DMA_WINDOW) == OPAL_SUCCESS;
}

bool opal_xscom_read(uint32_t chip_id, uint64_t addr, uint64_t *value)
{
    if (!opal_available()) return false;

    uint64_t value_be = 0;
    if (opal_call(chip_id, addr, (uintptr_t)&value_be, 0, 0, 0, 0, OPAL_XSCOM_READ) != OPAL_SUCCESS) {
        return false;
    }
    *value = __builtin_bswap64(value_be);
    return true;
}

bool opal_xscom_write(uint32_t chip_id, uint64_t addr, uint64_t value)
{
    if (!opal_available()) return false;

    return opal_call(chip_id, addr, value, 0, 0, 0, 0, OPAL_XSCOM_WRITE) == OPAL_SUCCESS;
}

bool opal_sensor_read(uint32_t sensor, uint32_t *value)
{
    if (!opal_available()) return false;

    // The second argument identifies the reading if it has to be delivered
    // later. We only accept readings that are returned straight away.
    uint32_t value_be = 0;
    if (opal_call(sensor, 0, (uintptr_t)&value_be, 0, 0, 0, 0, OPAL_SENSOR_READ) != OPAL_SUCCESS) {
        return false;
    }
    *value = __builtin_bswap32(value_be);
    return true;
}

void opal_reboot(void)
{
    if (!opal_available()) return;

    // The firmware may need to be polled before it acts on the request.
    for (int i = 0; i < 1000; i++) {
        int64_t status = opal_call(0, 0, 0, 0, 0, 0, 0, OPAL_CEC_REBOOT);
        if (status != OPAL_SUCCESS && status != OPAL_BUSY && status != OPAL_BUSY_EVENT) {
            return;
        }
        opal_poll_events();
        usleep(10000);
    }
}
