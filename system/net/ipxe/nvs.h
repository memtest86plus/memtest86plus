// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_NVS_H
#define IPXE_NVS_H
#include <stddef.h>
#include <stdint.h>

struct nvs_device {
    unsigned int word_len_log2;
    unsigned int size;
    unsigned int block_size;
    /* memtest86+ adaptation: no movable callbacks in permanent NVS state. */
#if 0
    int (*read)(struct nvs_device *nvs, unsigned int address, void *data, size_t len);
    int (*write)(struct nvs_device *nvs, unsigned int address, const void *data, size_t len);
#endif
};

#if 0
static inline int nvs_read(struct nvs_device *nvs, unsigned int address,
                           void *data, size_t len) {
    return nvs->read(nvs, address, data, len);
}
static inline int nvs_write(struct nvs_device *nvs, unsigned int address,
                            const void *data, size_t len) {
    return nvs->write(nvs, address, data, len);
}
#endif
#endif
