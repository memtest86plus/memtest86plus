// SPDX-License-Identifier: GPL-2.0
#ifndef _ACPI_H_
#define _ACPI_H_
/**
 * \file
 *
 * Provides support for ACPI (Find & parse tables)
 *
 *//*
 * Copyright (C) 2020-2022 Martin Whitaker.
 * Copyright (C) 2004-2026 Sam Demeulemeester.
 */

#include <stdbool.h>
#include <stdint.h>

#define FADT_PM_TMR_BLK_OFFSET      76
#define FADT_ARM_BOOT_ARCH_OFFSET   129
#define FADT_MINOR_REV_OFFSET       131
#define FADT_X_PM_TMR_BLK_OFFSET    208

/**
 * A struct containing various ACPI-related infos for later uses.
 */

typedef struct __attribute__ ((packed)) {
    uintptr_t   rsdp_addr;
    uintptr_t   madt_addr;
    uintptr_t   fadt_addr;
    uintptr_t   hpet_addr;
    uintptr_t   srat_addr;
    //uintptr_t   slit_addr;
    uintptr_t   mcfg_addr;
#if CONFIG_NETWORKING
    uintptr_t   dmar_addr;
    uintptr_t   ivrs_addr;
#endif
    uintptr_t   pm_addr;
    uint16_t    arm_boot_arch;
    uint8_t     ver_maj;
    uint8_t     ver_min;
    bool        pm_is_io;
} acpi_t;

/**
 * A struct for the headers of most ACPI tables.
 */
typedef struct {
    char        signature[4];   // "RSDT" or "XSDT"
    uint32_t    length;
    uint8_t     revision;
    uint8_t     checksum;
    char        oem_id[6];
    char        oem_table_id[8];
    char        oem_revision[4];
    char        creator_id[4];
    char        creator_revision[4];
} rsdt_header_t;

#define ACPI_HEADER_SIZE sizeof(rsdt_header_t)
#define ACPI_MAX_TABLE_LEN 65536

/**
 * The search step that located the ACPI RSDP (for debug).
 */
extern const char *rsdp_source;

/**
 * Global ACPI config struct
 */
extern acpi_t acpi_config;

/**
 * ACPI Table Checksum Function
 */
int acpi_checksum(const void *data, int length);

/**
 * Look for specific ACPI Tables Addresses (RSDP, MADT, ...)
 * and parse some of the tables
 */
void acpi_init(void);

#endif /* _ACPI_H_ */
