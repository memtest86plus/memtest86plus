// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_OPAL_H
#define PPC64_OPAL_H
/**
 * \file
 *
 * Provides access to the OPAL (OpenPOWER Abstraction Layer) firmware services
 * provided by skiboot on OpenPOWER machines. OPAL is big-endian: opal_call()
 * switches endianness around each call, and the wrappers below convert any
 * values passed by reference.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// OPAL return codes.

#define OPAL_SUCCESS            0
#define OPAL_PARAMETER          (-1)
#define OPAL_BUSY               (-2)
#define OPAL_PARTIAL            (-3)
#define OPAL_BUSY_EVENT         (-12)

// CPU thread states reported by opal_query_cpu_status().

#define OPAL_THREAD_INACTIVE    0   // held by the firmware, can be started
#define OPAL_THREAD_STARTED     1
#define OPAL_THREAD_UNAVAILABLE 2

// Flags for opal_reinit_cpus().

#define OPAL_REINIT_CPUS_HILE_BE    (1 << 0)
#define OPAL_REINIT_CPUS_HILE_LE    (1 << 1)
#define OPAL_REINIT_CPUS_MMU_RADIX  (1 << 3)

/**
 * Records the OPAL base and entry addresses given by the device tree. Must
 * be called before any other function here. Until then (or if the addresses
 * are zero) all the functions below fail harmlessly.
 */
void opal_init(uint64_t base_addr, uint64_t entry_addr);

/**
 * Writes the given string to the OPAL console, waiting (for a bounded time)
 * for space in the console buffer.
 */
void opal_console_write_string(const char *str);

/**
 * Returns a character read from the OPAL console, or -1 if none is available.
 */
int opal_console_read_char(void);

/**
 * Lets the firmware do its housekeeping (including moving console data).
 */
void opal_poll_events(void);

/**
 * Sets the endianness in which the CPUs take exceptions. All other CPUs must
 * be held by the firmware when this is called.
 */
int64_t opal_reinit_cpus(uint64_t flags);

/**
 * Starts the CPU thread with the given hardware ID at the given address. The
 * thread starts in big-endian real mode with its hardware ID in r3.
 */
int64_t opal_start_cpu(uint64_t hw_id, uint64_t start_addr);

/**
 * Gets the state of the CPU thread with the given hardware ID.
 */
int64_t opal_query_cpu_status(uint64_t hw_id, uint8_t *status);

/**
 * Reads a value of the given size (1, 2 or 4 bytes) from the configuration
 * space of a PCI function. phb_id identifies the host bridge, and bdfn is
 * the bus number << 8 | device number << 3 | function number. Returns all
 * ones if the read fails.
 */
uint32_t opal_pci_config_read(uint64_t phb_id, uint32_t bdfn, uint32_t offset, int size);

/**
 * Writes a value of the given size (1, 2 or 4 bytes) to the configuration
 * space of a PCI function.
 */
void opal_pci_config_write(uint64_t phb_id, uint32_t bdfn, uint32_t offset, int size, uint32_t value);

/**
 * Returns a PCI host bridge's tables to their initial state, in which none
 * of the devices behind it can access memory. Returns true on success.
 */
bool opal_pci_reset_tables(uint64_t phb_id);

/**
 * Resets the devices behind a PCI host bridge, by asserting the reset signal
 * to its slot, and waits for the link to them to come back up. The devices
 * lose their configuration. Returns true on success.
 */
bool opal_pci_reset_slot(uint64_t phb_id);

/**
 * Puts all the devices behind a PCI host bridge in the given group. Returns
 * true on success.
 */
bool opal_pci_set_pe_all(uint64_t phb_id, uint64_t pe_number);

/**
 * Allows the devices in the given group behind a PCI host bridge to access
 * memory through the given translation table, which covers PCI addresses
 * from 0 upwards. Each 8 byte big-endian entry in the table gives the CPU
 * address of a page of the given size, with the low two bits set if the
 * page can be read and written. The table size is in bytes and must be a
 * power of two, at least 4KB. Returns true on success.
 */
bool opal_pci_map_dma_window(uint64_t phb_id, uint64_t pe_number, uint64_t table_addr, uint64_t table_size, uint64_t page_size);

/**
 * Reads or writes one of a processor chip's internal (SCOM) registers. The
 * chips are identified by the IDs given in the device tree. Return false on
 * failure.
 */
bool opal_xscom_read(uint32_t chip_id, uint64_t addr, uint64_t *value);
bool opal_xscom_write(uint32_t chip_id, uint64_t addr, uint64_t value);

/**
 * Reads one of the firmware's sensors, which are identified by the handles
 * given in the device tree. Returns false if the reading isn't available.
 * Temperatures are in degrees Celsius.
 */
bool opal_sensor_read(uint32_t sensor, uint32_t *value);

/**
 * Reboots the machine. Returns only on failure.
 */
void opal_reboot(void);

#endif // PPC64_OPAL_H
