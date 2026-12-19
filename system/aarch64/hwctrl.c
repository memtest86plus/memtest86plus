// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2020-2022 Martin Whitaker.
// Copyright (C) 2026 Sam Demeulemeester

#include "stddef.h"

#include "boot.h"
#include "bootparams.h"
#include "efi.h"

#include "fdt.h"
#include "mmio.h"
#include "unistd.h"

#include "vmem.h"

#include "psci.h"

#include "hwctrl.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// Apple SoC watchdog ("apple,wdt" or "apple,t8103-wdt"). WD1 is the system
// reset watchdog, as used by Linux (apple_wdt.c) and U-Boot.

#define APPLE_WDT_WD1_CUR_TIME      0x10
#define APPLE_WDT_WD1_BITE_TIME     0x14
#define APPLE_WDT_WD1_CTRL          0x1c
#define APPLE_WDT_CTRL_RESET_EN     (1 << 2)

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static efi_runtime_services_t   *efi_rs_table = NULL;

static uintptr_t                apple_wdt_base = 0;

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void hwctrl_init(void)
{
    boot_params_t *boot_params = (boot_params_t *)boot_params_addr;
    if (boot_params->efi_info.loader_signature == EFI64_LOADER_SIGNATURE) {
        uintptr_t system_table_addr = (uintptr_t)boot_params->efi_info.sys_tab_hi << 32 | boot_params->efi_info.sys_tab;
        if (system_table_addr != 0) {
            // The EFI tables live in runtime services memory, which is not
            // included in our page tables, so map them before use.
            system_table_addr = map_region(system_table_addr, sizeof(efi64_system_table_t), false);
            if (system_table_addr != 0) {
                efi64_system_table_t *sys_table = (efi64_system_table_t *)system_table_addr;
                uintptr_t rs_table_addr = map_region(sys_table->runtime_services, sizeof(efi_runtime_services_t), false);
                efi_rs_table = (efi_runtime_services_t *)rs_table_addr;
            }
        }
    }
}

void hwctrl_disable_watchdog(void)
{
    // Newer trees (e.g. t602x) only list "apple,t8103-wdt" as generic name.
    fdt_device_t wdt;
    if (!fdt_find_device("apple,wdt", 0, &wdt) && !fdt_find_device("apple,t8103-wdt", 0, &wdt)) {
        return;
    }
    if (wdt.size < APPLE_WDT_WD1_CTRL + 4) {
        return;
    }
    uintptr_t base = map_region(wdt.addr, wdt.size, false);
    if (base == 0) {
        return;
    }
    apple_wdt_base = base;  // kept for reboot()
    // Restart the count before stopping, in case it is about to expire.
    mmio_write32((uint32_t *)(base + APPLE_WDT_WD1_CUR_TIME), 0);
    mmio_write32((uint32_t *)(base + APPLE_WDT_WD1_CTRL), 0);
}

void reboot(void)
{
    // Prefer PSCI. This only returns if PSCI is unavailable.
    psci_system_reset();

    // On Apple Silicon, U-Boot's EFI ResetSystem returns without resetting,
    // so make the watchdog bite now, as Linux does (apple_wdt_restart).
    if (apple_wdt_base != 0) {
        mmio_write32((uint32_t *)(apple_wdt_base + APPLE_WDT_WD1_CTRL), APPLE_WDT_CTRL_RESET_EN);
        mmio_write32((uint32_t *)(apple_wdt_base + APPLE_WDT_WD1_BITE_TIME), 0);
        mmio_write32((uint32_t *)(apple_wdt_base + APPLE_WDT_WD1_CUR_TIME), 0);
        (void)mmio_read32((uint32_t *)(apple_wdt_base + APPLE_WDT_WD1_CUR_TIME));
        usleep(1000000);
    }

    if (efi_rs_table != NULL) {
        efi_rs_table->reset_system(EFI_RESET_COLD, 0, 0);
        usleep(1000000);
    } else {
        while (1);
    }
}

void floppy_off()
{
    // No floppy on this architecture.
}

void cursor_off()
{
    // No text-mode cursor on this architecture.
}
