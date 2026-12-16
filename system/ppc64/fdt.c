// SPDX-License-Identifier: GPL-2.0
//
// A minimal read-only flattened device tree parser. See fdt.h.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fdt.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define FDT_MAGIC               0xd00dfeed

// Header field offsets.

#define FDT_HDR_MAGIC           0
#define FDT_HDR_TOTAL_SIZE      4
#define FDT_HDR_OFF_STRUCT      8
#define FDT_HDR_OFF_STRINGS     12
#define FDT_HDR_OFF_MEM_RSVMAP  16
#define FDT_HDR_VERSION         20
#define FDT_HDR_SIZE_STRINGS    32
#define FDT_HDR_SIZE_STRUCT     36

// Structure block tokens.

#define FDT_BEGIN_NODE          1
#define FDT_END_NODE            2
#define FDT_PROP                3
#define FDT_NOP                 4
#define FDT_END                 9

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

bool fdt_is_valid(const void *fdt)
{
    // We need the structure block size, which was added in version 17.
    return fdt != NULL
        && fdt_read32((const uint8_t *)fdt + FDT_HDR_MAGIC) == FDT_MAGIC
        && fdt_read32((const uint8_t *)fdt + FDT_HDR_VERSION) >= 17;
}

bool fdt_reserved_range(const void *fdt, int n, uint64_t *addr, uint64_t *size)
{
    const uint8_t *base = (const uint8_t *)fdt;
    uint32_t total_size = fdt_read32(base + FDT_HDR_TOTAL_SIZE);
    uint32_t map_offset = fdt_read32(base + FDT_HDR_OFF_MEM_RSVMAP);

    // The map is terminated by an entry with a zero address and size.
    for (int i = 0; i <= n; i++) {
        uint32_t entry_offset = map_offset + 16 * i;
        if (entry_offset < map_offset || entry_offset + 16 > total_size) {
            return false;
        }
        *addr = fdt_read64(base + entry_offset);
        *size = fdt_read64(base + entry_offset + 8);
        if (*addr == 0 && *size == 0) {
            return false;
        }
    }
    return true;
}

void fdt_begin(fdt_walk_t *walk, const void *fdt)
{
    const uint8_t *base = (const uint8_t *)fdt;

    walk->struct_ptr   = base + fdt_read32(base + FDT_HDR_OFF_STRUCT);
    walk->struct_end   = walk->struct_ptr + fdt_read32(base + FDT_HDR_SIZE_STRUCT);
    walk->strings      = (const char *)base + fdt_read32(base + FDT_HDR_OFF_STRINGS);
    walk->strings_size = fdt_read32(base + FDT_HDR_SIZE_STRINGS);
    walk->name = "";
    walk->data = NULL;
    walk->size = 0;
}

fdt_item_type_t fdt_next(fdt_walk_t *walk)
{
    while (walk->struct_ptr + 4 <= walk->struct_end) {
        uint32_t token = fdt_read32(walk->struct_ptr);
        walk->struct_ptr += 4;

        switch (token) {
          case FDT_BEGIN_NODE:
            {
                // The node name is a null terminated string, padded to a
                // multiple of four bytes.
                const uint8_t *name = walk->struct_ptr;
                const uint8_t *p = name;
                while (p < walk->struct_end && *p != '\0') {
                    p++;
                }
                if (p >= walk->struct_end) {
                    return FDT_ITEM_END;
                }
                walk->struct_ptr = name + (((p - name) + 1 + 3) & ~(uintptr_t)3);
                walk->name = (const char *)name;
                return FDT_ITEM_BEGIN_NODE;
            }
          case FDT_END_NODE:
            return FDT_ITEM_END_NODE;
          case FDT_PROP:
            {
                if (walk->struct_ptr + 8 > walk->struct_end) {
                    return FDT_ITEM_END;
                }
                uint32_t size        = fdt_read32(walk->struct_ptr);
                uint32_t name_offset = fdt_read32(walk->struct_ptr + 4);
                const uint8_t *data  = walk->struct_ptr + 8;
                if (size > (uintptr_t)(walk->struct_end - data) || name_offset >= walk->strings_size) {
                    return FDT_ITEM_END;
                }
                walk->struct_ptr = data + ((size + 3) & ~(uint32_t)3);
                walk->name = walk->strings + name_offset;
                walk->data = data;
                walk->size = size;
                return FDT_ITEM_PROPERTY;
            }
          case FDT_NOP:
            break;
          default:
            return FDT_ITEM_END;
        }
    }
    return FDT_ITEM_END;
}
