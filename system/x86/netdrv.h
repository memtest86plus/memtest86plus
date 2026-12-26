// SPDX-License-Identifier: GPL-2.0
#ifndef NETDRV_H
#define NETDRV_H
/**
 * \file
 *
 * Interface between netlog and the network card drivers. To add a card family:
 * write netdrv_<family>.c, declare its netdrv_t below, add it to drivers[] in
 * netlog.c and the object file to build/x86_64/Makefile. A driver only sends.
 */

#include <stdbool.h>
#include <stdint.h>

#define NETDRV_SLOTS        4           // transmit descriptors a driver has to provide
#define NETDRV_RING_SIZE    512         // bytes at the start of the DMA page for the driver's ring

typedef struct {
    bool            (*match)(uint16_t vendor_id, uint16_t device_id, uint8_t revision);
    // mmio: first memory BAR, mapped. dma_page: zeroed, below 4GB, virtual = physical.
    bool            (*init)(uint16_t device_id, uintptr_t mmio, uintptr_t dma_page);
    bool            (*link_is_up)(void);
    bool            (*slot_busy)(int slot);
    void            (*kick)(void);      // ask the card again to look for frames; must be harmless when there are none
    // The slots are used in turn. The frame stays unchanged until the slot is used again.
    bool            (*send)(int slot, uintptr_t frame, int length);
    void            (*stop)(void);
} netdrv_t;

extern const netdrv_t netdrv_realtek;

#endif // NETDRV_H
