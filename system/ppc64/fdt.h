// SPDX-License-Identifier: GPL-2.0
#ifndef PPC64_FDT_H
#define PPC64_FDT_H
/**
 * \file
 *
 * Provides a minimal read-only parser for a flattened device tree (FDT), as
 * passed to us by the firmware or by kexec. All values in the device tree
 * are big-endian.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * The kinds of item found when walking the device tree.
 */
typedef enum {
    FDT_ITEM_BEGIN_NODE,    // name is the node name (including any unit address)
    FDT_ITEM_END_NODE,
    FDT_ITEM_PROPERTY,      // name is the property name, data/size its value
    FDT_ITEM_END            // the end of the tree, or a malformed tree
} fdt_item_type_t;

/**
 * The state of a walk through the device tree. Initialise with fdt_begin().
 */
typedef struct {
    const uint8_t  *struct_ptr;
    const uint8_t  *struct_end;
    const char     *strings;
    uint32_t        strings_size;
    // Set by fdt_next():
    const char     *name;
    const uint8_t  *data;
    uint32_t        size;
} fdt_walk_t;

/**
 * Reads a big-endian 32-bit value.
 */
static inline uint32_t fdt_read32(const void *ptr)
{
    const uint8_t *p = (const uint8_t *)ptr;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

/**
 * Reads a big-endian 64-bit value.
 */
static inline uint64_t fdt_read64(const void *ptr)
{
    const uint8_t *p = (const uint8_t *)ptr;
    return (uint64_t)fdt_read32(p) << 32 | fdt_read32(p + 4);
}

/**
 * Reads a big-endian value made up of the given number of 32-bit cells
 * (values wider than 64 bits are truncated to the low 64 bits).
 */
static inline uint64_t fdt_read_cells(const void *ptr, int cells)
{
    const uint8_t *p = (const uint8_t *)ptr;
    uint64_t value = 0;
    for (int i = 0; i < cells; i++) {
        value = value << 32 | fdt_read32(p + 4 * i);
    }
    return value;
}

/**
 * Returns true if two strings are the same. Either may be NULL, which is
 * the same as nothing.
 */
static inline bool fdt_str_equal(const char *s1, const char *s2)
{
    if (s1 == NULL || s2 == NULL) {
        return false;
    }
    while (*s1 != '\0' && *s1 == *s2) {
        s1++;
        s2++;
    }
    return *s1 == *s2;
}

/**
 * Returns true if a string starts with the given prefix.
 */
static inline bool fdt_str_has_prefix(const char *str, const char *prefix)
{
    while (*prefix != '\0' && *str == *prefix) {
        str++;
        prefix++;
    }
    return *prefix == '\0';
}

/**
 * Returns true if fdt points to a device tree we can parse.
 */
bool fdt_is_valid(const void *fdt);

/**
 * Gets the n'th entry in the memory reservation map. Returns false when
 * there are no more entries.
 */
bool fdt_reserved_range(const void *fdt, int n, uint64_t *addr, uint64_t *size);

/**
 * Starts a walk through the device tree.
 */
void fdt_begin(fdt_walk_t *walk, const void *fdt);

/**
 * Advances to the next item in the device tree and returns its type.
 */
fdt_item_type_t fdt_next(fdt_walk_t *walk);

#endif // PPC64_FDT_H
