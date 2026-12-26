// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2020-2022 Martin Whitaker.
//
// Derived from an extract of memtest86+ lib.c:
//
// lib.c - MemTest-86  Version 3.4
//
// Released under version 2 of the Gnu Public License.
// By Chris Brady

#include "stddef.h"

#include "boot.h"
#include "bootparams.h"
#include "efi.h"

#include "io.h"
#include "memrw.h"
#include "memsize.h"
#include "vmem.h"

#include "unistd.h"

#include "hwctrl.h"

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static efi_runtime_services_t   *efi_rs_table = NULL;

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void hwctrl_init(void)
{
    boot_params_t *boot_params = (boot_params_t *)boot_params_addr;
#if (ARCH_BITS == 64)
    if (boot_params->efi_info.loader_signature == EFI64_LOADER_SIGNATURE) {
        uintptr_t system_table_addr = (uintptr_t)boot_params->efi_info.sys_tab_hi << 32 | boot_params->efi_info.sys_tab;
        if (system_table_addr != 0) {
            efi64_system_table_t *sys_table = (efi64_system_table_t *)system_table_addr;
            efi_rs_table = (efi_runtime_services_t *)sys_table->runtime_services;
        }
    }
#else
    if (boot_params->efi_info.loader_signature == EFI32_LOADER_SIGNATURE) {
        uintptr_t system_table_addr = boot_params->efi_info.sys_tab;
        if (system_table_addr != 0) {
            efi32_system_table_t *sys_table = (efi32_system_table_t *)system_table_addr;
            efi_rs_table = (efi_runtime_services_t *)(uintptr_t)sys_table->runtime_services;
        }
    }
#endif
}

#if (ARCH_BITS == 64)
#define NVRAM_STACK_SIZE    32768

static const uint16_t   nvram_name[] = u"Mt86PlusReport";
static const efi_guid_t nvram_guid   = { 0x5d1f7a42, 0x3c0e, 0x4b7b, { 0x9a, 0x61, 0x6d, 0x74, 0x38, 0x36, 0x70, 0x6c } };

static uint8_t      nvram_stack[NVRAM_STACK_SIZE] __attribute__((aligned(16)));
static const void   *nvram_data;
static uintptr_t    nvram_size;
static efi_status_t nvram_status;

static void nvram_call(void)
{
    // Non-volatile, boot service access, runtime access.
    nvram_status = efi_rs_table->set_variable(nvram_name, &nvram_guid, 7, nvram_size, nvram_data);
}

bool nvram_store(const void *data, uintptr_t size)
{
    if (efi_rs_table == NULL) return false;

    // The firmware expects physical addresses: restore the identity mapping
    // of the third and fourth GB, which we use for our own windows.
    for (uintptr_t i = 0; i < 512; i++) {
        pd2[i] = (SIZE_C(2,GB) + (i << VM_PAGE_SHIFT)) + 0x83;
        pd3[i] = (SIZE_C(3,GB) + (i << VM_PAGE_SHIFT)) + 0x83;
    }
    __asm__ __volatile__ ("movq %%cr3, %%rax; movq %%rax, %%cr3" : : : "rax", "memory");

    nvram_data = data;
    nvram_size = size;
    call_on_stack(nvram_call, nvram_stack + NVRAM_STACK_SIZE);
    return nvram_status == EFI_SUCCESS;
}
#else
bool nvram_store(const void *data, uintptr_t size)
{
    (void)data; (void)size;
    return false;
}
#endif

void reboot(void)
{
    // Use cf9 method as first try
    uint8_t cf9 = inb(0xcf9) & ~6;
    outb(cf9|2, 0xcf9); // Request hard reset
    usleep(50);
    outb(cf9|6, 0xcf9); // Actually do the reset
    usleep(50);

    // If we have UEFI, try EFI reset service
    if (efi_rs_table != NULL) {
        efi_rs_table->reset_system(EFI_RESET_COLD, 0, 0);
        usleep(1000000);
    }

     // Still here? try the PORT 0x64 method
    outb(0xfe, 0x64);
    usleep(150000);

    if (efi_rs_table == NULL) {
        // In last resort, (very) obsolete reboot method using BIOS
        bda_write16(0x472, 0x1234);
    }
}

void floppy_off()
{
    // Stop the floppy motor.
    outb(0x8, 0x3f2);
}

void cursor_off()
{
    // Set HW cursor off screen.
    outb(0x0f, 0x3d4);
    outb(0xff, 0x3d5);

    outb(0x0e, 0x3d4);
    outb(0xff, 0x3d5);
}
