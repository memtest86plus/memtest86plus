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
 * Reboots the machine. Returns only on failure.
 */
void opal_reboot(void);

#endif // PPC64_OPAL_H
