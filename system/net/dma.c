// SPDX-License-Identifier: GPL-2.0-only

#include "dma.h"
#include "packet.h"
#include "../acpi.h"
#include "../heap.h"
#include "../vmem.h"
#include "../memsize.h"
#include "../../lib/string.h"


/* ACPI table header plus the fixed part of the DMAR/IVRS table. */
typedef struct __attribute__((packed)) {
    rsdt_header_t acpi;
    uint8_t host_address_width;
    uint8_t flags;
    uint8_t reserved[10];
} dmar_header_t;
_Static_assert(sizeof(dmar_header_t) == ACPI_HEADER_SIZE + 12, "DMAR header layout");

typedef struct __attribute__((packed)) {
    rsdt_header_t acpi;
    uint8_t iv_info[4];
    uint8_t reserved[8];
} ivrs_header_t;
_Static_assert(sizeof(ivrs_header_t) == ACPI_HEADER_SIZE + 12, "IVRS header layout");

enum {
    DMAR_TYPE_DRHD = 0x0000,
    IVHD_TYPE_10 = 0x0010,
    IVHD_TYPE_11 = 0x0011,
    IVHD_TYPE_40 = 0x0040,
};

bool net_arena_create_impl(net_arena_t *a, size_t size, size_t alignment)
{
    *a = (net_arena_t){0};
    if (!size || size > UINT32_MAX || size > SIZE_MAX - (PAGE_SIZE - 1)) {
        return false;
    }
    size = (size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (size > UINT32_MAX) {
        return false;
    }
    uintptr_t mark = heap_mark(HEAP_TYPE_HM_1);
    uintptr_t physical = heap_alloc(HEAP_TYPE_HM_1, size, alignment);
    if (!physical) {
        return false;
    }
    if ((uint64_t)physical + size > UINT64_C(0x100000000)) {
        heap_rewind(HEAP_TYPE_HM_1, mark);
        return false;
    }
    uintptr_t cpu = map_region(physical, size, false);
    if (!cpu) {
        heap_rewind(HEAP_TYPE_HM_1, mark);
        return false;
    }
    *a = (net_arena_t){.physical = physical, .cpu = cpu, .size = size};
    memset((void *)cpu, 0, size);
    return true;
}

void *net_arena_take(net_arena_t *a, size_t size, size_t alignment, uint32_t *offset)
{
    if (!a || !offset || !size || !alignment ||
        (alignment & (alignment - 1)) || alignment > UINT32_MAX ||
        a->used > UINT32_MAX - (alignment - 1)) {
        return NULL;
    }
    uint32_t start = (a->used + alignment - 1) & ~(alignment - 1);
    if (start > a->size || size > a->size - start) {
        return NULL;
    }
    void *ptr = net_arena_cpu(a, start, size);
    if (!ptr) {
        return NULL;
    }
    /* start <= a->size and size <= a->size - start, so start + size fits in a->size and the assignment cannot wrap. */
    *offset = start;
    a->used = start + size;
    return ptr;
}

bool net_arena_reset(net_arena_t *a, uint32_t used)
{
    if (!a || used > a->size) {
        return false;
    }
    a->used = used;
    return true;
}

void *net_arena_cpu(const net_arena_t *a, uint32_t offset, size_t size)
{
    if (!a || offset > a->size || size > a->size - offset || offset > UINTPTR_MAX - a->cpu) {
        return NULL;
    }
    return (void *)(a->cpu + offset);
}

uint64_t net_arena_dma(const net_arena_t *a, uint32_t offset)
{
    if (!a) {
        return 0;
    }
    return offset < a->size && offset <= UINT64_MAX - a->physical ? a->physical + offset : 0;
}

static bool add_iommu_unit(net_iommu_t *desc, uint64_t base)
{
    if (!base) {
        return false;
    }
    /* Some firmware emits duplicate DRHD/IVHD entries for the same unit;
     * skip them instead of rejecting an otherwise valid table. */
    for (unsigned i = 0; i < desc->unit_count; i++) {
        if (desc->units[i] == base) {
            return true;
        }
    }
    if (desc->unit_count == NET_IOMMU_MAX_UNITS) {
        return false;
    }
    desc->units[desc->unit_count++] = base;
    return true;
}

bool net_dmar_parse(const uint8_t *table, uint32_t length, net_iommu_t *desc)
{
    if (!desc) {
        return false;
    }
    memset(desc, 0, sizeof(*desc));
    if (!table || length < sizeof(dmar_header_t)) {
        return false;
    }
    uint32_t declared;
    declared = read_le32(table + 4);
    if (declared != length || memcmp(table, "DMAR", 4) != 0) {
        return false;
    }
    for (uint32_t off = sizeof(dmar_header_t); off <= length - 4;) {
        uint16_t type = read_le16(table + off);
        uint16_t sub_len = read_le16(table + off + 2);
        if (sub_len < 4 || sub_len > length - off) {
            goto fail;
        }
        if (type == DMAR_TYPE_DRHD) { /* DRHD: 16-byte header, then device scopes */
            if (sub_len < 16) {
                goto fail;
            }
            uint64_t base;
            base = read_le64(table + off + 8);
            if (!add_iommu_unit(desc, base)) {
                goto fail;
            }
            for (uint32_t s = 16; s < sub_len;) {
                /* Scope: type, length, reserved (2), enum id, start bus, path... */
                if (sub_len - s < 6) {
                    goto fail;
                }
                uint8_t scope_len = table[off + s + 1];
                if (scope_len < 6 || (scope_len - 6) & 1 ||
                    scope_len > sub_len - s) {
                    goto fail;
                }
                s += scope_len;
            }
        }
        off += sub_len;
    }
    if (!desc->unit_count) {
        goto fail;
    }
    desc->valid = true;
    desc->kind = NET_IOMMU_INTEL;
    return true;
fail:
    memset(desc, 0, sizeof(*desc));
    return false;
}

bool net_ivrs_parse(const uint8_t *table, uint32_t length, net_iommu_t *desc)
{
    if (!desc) {
        return false;
    }
    memset(desc, 0, sizeof(*desc));
    if (!table || length < sizeof(ivrs_header_t)) {
        return false;
    }
    uint32_t declared;
    declared = read_le32(table + 4);
    if (declared != length || memcmp(table, "IVRS", 4) != 0) {
        return false;
    }
    for (uint32_t off = sizeof(ivrs_header_t); off <= length - 4;) {
        uint8_t type = table[off];
        uint16_t sub_len = read_le16(table + off + 2);
        if (sub_len < 4 || sub_len > length - off) {
            goto fail;
        }
        /* IVHD type 10h/11h/40h share the base address at offset 8. Device
         * entries are not needed to locate the remapping unit. */
        if (type == IVHD_TYPE_10 || type == IVHD_TYPE_11 || type == IVHD_TYPE_40) {
            if (sub_len < 18) {
                goto fail;
            }
            uint64_t base;
            base = read_le64(table + off + 8);
            if (!add_iommu_unit(desc, base)) {
                goto fail;
            }
        }
        off += sub_len;
    }
    if (!desc->unit_count) {
        goto fail;
    }
    desc->valid = true;
    desc->kind = NET_IOMMU_AMD;
    return true;
fail:
    memset(desc, 0, sizeof(*desc));
    return false;
}

#ifndef NET_HOSTED
/* ACPI tables inspected before heap can overwrite boot data. */
static const uint8_t *table(uint64_t physical, size_t size)
{
    if (!physical || !size || physical > UINTPTR_MAX || size - 1 > UINTPTR_MAX - physical) {
        return NULL;
    }
    uintptr_t cpu = map_region(physical, size, true);
    return cpu ? (const uint8_t *)cpu : NULL;
}

/* Validate and map an ACPI table, reusing the header mapping when the full table fits in the same physical page. */
static const uint8_t *acpi_checked_table(uint64_t physical, uint32_t *length)
{
    const uint8_t *hdr = table(physical, ACPI_HEADER_SIZE);
    if (!hdr) {
        return NULL;
    }
    uint32_t len = read_le32(hdr + 4);
    if (len < ACPI_HEADER_SIZE || len > ACPI_MAX_TABLE_LEN) {
        return NULL;
    }
    const uint8_t *full;
    if (len <= PAGE_SIZE - (physical & (PAGE_SIZE - 1))) {
        full = hdr;
    } else {
        full = table(physical, len);
    }
    if (!full || acpi_checksum(full, len)) {
        return NULL;
    }
    *length = len;
    return full;
}

static bool net_dma_platform_parse(uint64_t physical, bool intel, net_iommu_t *desc)
{
    memset(desc, 0, sizeof(*desc));
    if (!physical) {
        desc->valid = true;
        return true; /* No IOMMU tables. */
    }
    uint32_t length;
    const uint8_t *full = acpi_checked_table(physical, &length);
    if (!full) {
        return false;
    }
    return intel ? net_dmar_parse(full, length, desc) : net_ivrs_parse(full, length, desc);
}

static __attribute__((noinline)) bool net_dma_platform_ignored(uint64_t physical, bool intel)
{
    net_iommu_t ignored;
    return net_dma_platform_parse(physical, intel, &ignored);
}

/* Parse DMAR or IVRS using the acpi_config pointers. Zero pointers mean no IOMMU. A present but malformed table fails safely. */
bool net_dma_platform_safe(net_iommu_t *desc)
{
    uint64_t dmar = acpi_config.dmar_addr;
    bool intel = dmar != 0;
    uint64_t physical = intel ? dmar : acpi_config.ivrs_addr;
    if (!desc) {
        return net_dma_platform_ignored(physical, intel);
    }
    return net_dma_platform_parse(physical, intel, desc);
}

#endif
