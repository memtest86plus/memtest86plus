// SPDX-License-Identifier: GPL-2.0
//
// Stands in for the code the lite build leaves out: USB, SPD and SMBus, ACPI
// and EFI setup. The tree's own headers are used, so an API change there
// breaks this build instead of going unnoticed.
//
// Copyright (C) 2026 Sam Demeulemeester

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "acpi.h"
#include "fat32.h"
#include "i2c_x86.h"
#include "spd.h"
#include "usbhcd.h"
#include "usbmsd.h"

//------------------------------------------------------------------------------
// USB
//------------------------------------------------------------------------------

usb_init_options_t usb_init_options = USB_DEFAULT_INIT;

bool usb_mass_storage_found = false;

char usb_msd_name[64] = "";

void find_usb_keyboards(bool pause_if_none)
{
    (void)pause_if_none;
}

uint8_t get_usb_keycode(void)
{
    return 0;
}

void usb_rearm_keyboards(void)
{
}

bool usb_hcd_available(void)
{
    return false;
}

bool usb_save_possible(void)
{
    return false;
}

bool usb_scan_for_msd(void)
{
    return false;
}

void usb_forget_msd(void)
{
}

bool find_usb_mass_storage(usb_msd_t *msd)
{
    (void)msd;
    return false;
}

bool msd_init(usb_msd_t *msd)
{
    (void)msd;
    return false;
}

bool fat32_mount(fat32_fs_t *fs, usb_msd_t *msd, uint8_t *buf)
{
    (void)fs; (void)msd; (void)buf;
    return false;
}

bool fat32_next_filename(fat32_fs_t *fs, char *name_out)
{
    (void)fs; (void)name_out;
    return false;
}

bool fat32_write_file(fat32_fs_t *fs, const char *name_8_3, const void *data, uint32_t size)
{
    (void)fs; (void)name_8_3; (void)data; (void)size;
    return false;
}

//------------------------------------------------------------------------------
// SPD and SMBus
//------------------------------------------------------------------------------

ram_info_t ram = { 0, 0, 0, 0, 0, 0, "N/A"};

ram_slot_info_t ram_slot_info[MAX_SPD_SLOT];

spd_info spd_slot_cache[MAX_SPD_SLOT];

const char *get_jep106_name(uint16_t jedec_code)
{
    (void)jedec_code;
    return NULL;
}

int print_spd_startup_info(void)
{
    return 0;
}

uint8_t get_spd_hub_register(uint8_t slot_idx, uint8_t spd_hub_adr)
{
    (void)slot_idx; (void)spd_hub_adr;
    return 0;
}

//------------------------------------------------------------------------------
// ACPI
//------------------------------------------------------------------------------

const char *rsdp_source = "";

acpi_t acpi_config;

// Not a stub: the MP table search in smp.c uses it too.
int acpi_checksum(const void *data, int length)
{
    uint8_t sum = 0;

    const uint8_t *ptr = data;
    while (length--) {
        sum += *ptr++;
    }
    return sum;
}

void acpi_init(void)
{
}

//------------------------------------------------------------------------------
// EFI setup
//------------------------------------------------------------------------------

// Only called from the EFI entry points in startup32.S, which can't return.
void *efi_setup(void)
{
    while (1) {
        __asm__ ("hlt");
    }
}
