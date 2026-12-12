// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_PCI_H
#define IPXE_PCI_H
#include <stdint.h>
#include <ipxe/compiler.h>
#include <ipxe/device.h>
#include <ipxe/dma.h>

struct net_interface;

#define PCI_VENDOR_ID 0x00
#define PCI_DEVICE_ID 0x02
#define PCI_COMMAND 0x04
#define PCI_COMMAND_IO 0x0001
#define PCI_COMMAND_MEM 0x0002
#define PCI_COMMAND_MASTER 0x0004
#define PCI_REVISION 0x08
#define PCI_CACHE_LINE_SIZE 0x0c
#define PCI_LATENCY_TIMER 0x0d
#define PCI_PM_CTRL 0x04
#define PCI_PM_CTRL_STATE_MASK 0x0003
#define PCI_PM_CTRL_PME_ENABLE 0x0100
#define PCI_PM_CTRL_PME_STATUS 0x8000
#define PCI_EXP_DEVCTL 0x08
#define PCI_STATUS 0x06
#define PCI_STATUS_DETECTED_PARITY 0x8000
#define PCI_STATUS_SIG_SYSTEM_ERROR 0x4000
#define PCI_STATUS_REC_MASTER_ABORT 0x2000
#define PCI_STATUS_REC_TARGET_ABORT 0x1000
#define PCI_STATUS_SIG_TARGET_ABORT 0x0800
#define PCI_STATUS_PARITY 0x0100
#define PCI_ERR_UNCOR_STATUS 0x104
#define PCI_BASE_ADDRESS_0 0x10
#define PCI_BASE_ADDRESS_2 0x18
#define PCI_BASE_ADDRESS_4 0x20
#define PCI_SUBSYSTEM_VENDOR_ID 0x2c
#define PCI_SUBSYSTEM_ID 0x2e
#define PCI_COMMAND_INVALIDATE 0x0010
#define PCI_COMMAND_PARITY 0x0040
#define PCI_COMMAND_SERR 0x0100
#define PCI_COMMAND_INTX_DISABLE 0x0400
#define PCI_CAP_ID_PCIX 0x07
#define PCI_CAP_ID_EXP 0x10
#define PCI_ANY_ID 0xffff

struct pci_device_id {
    uint16_t vendor;
    uint16_t device;
    uint16_t driver_data;
};

_Static_assert(sizeof(struct pci_device_id) == 6, "PCI ID record size");

/* memtest86+ adaptation: compact ID records; reject driver_data above 16 bits. */
#define PCI_ROM_DATA(data) \
    ((data) + (int)sizeof(struct { int:-!!((data) > UINT16_MAX); }))
#define PCI_ROM(vid, did, shortname, longname, data) \
    { .vendor = (vid), .device = (did), .driver_data = PCI_ROM_DATA(data) }

struct pci_device {
    struct device dev;
    struct dma_device dma;
    unsigned long membase;
    unsigned long ioaddr;
    uint32_t busdevfn;
    /* memtest86+ adaptation: use driver_data; no movable ID-table pointers. */
#if 0
    struct pci_device_id *id;
#endif
    uint16_t vendor;
    uint16_t device;
    uint32_t class;
    uint8_t irq;
    uint8_t hdrtype;
    uint16_t command;
    unsigned long driver_data;
    void *drvdata;
    struct net_interface *iface;
};

struct pci_driver {
    const char *name;
    unsigned int id_count;
    struct pci_device_id *ids;
    int (*probe)(struct pci_device *pci);
    void (*remove)(struct pci_device *pci);
};

#define PCI_FUNC(busdevfn) ((unsigned int)((busdevfn) & 7))
#define PCI_BUSDEVFN(bus, dev, fn) (((bus) << 8) | ((dev) << 3) | (fn))

void *pci_ioremap(struct pci_device *pci, unsigned long bus_addr, size_t len) __ipxe_nonnull(1);
static inline __ipxe_nonnull(1) void pci_set_drvdata(struct pci_device *pci, void *data) {
    pci->drvdata = data;
}
static inline __ipxe_nonnull(1) void *pci_get_drvdata(struct pci_device *pci) {
    return pci->drvdata;
}
void adjust_pci_device(struct pci_device *pci) __ipxe_nonnull(1);
uint8_t pci_read_config8(struct pci_device *pci, unsigned int where) __ipxe_nonnull(1);
uint16_t pci_read_config16(struct pci_device *pci, unsigned int where) __ipxe_nonnull(1);
uint32_t pci_read_config32(struct pci_device *pci, unsigned int where) __ipxe_nonnull(1);
void pci_write_config8(struct pci_device *pci, unsigned int where, uint8_t value) __ipxe_nonnull(1);
void pci_write_config16(struct pci_device *pci, unsigned int where, uint16_t value) __ipxe_nonnull(1);
void pci_write_config32(struct pci_device *pci, unsigned int where, uint32_t value) __ipxe_nonnull(1);

static inline __ipxe_nonnull(1,3) int pci_read_config_byte(struct pci_device *pci, unsigned int where,
                                       uint8_t *value) {
    *value = pci_read_config8(pci, where);
    return 0;
}
static inline __ipxe_nonnull(1,3) int pci_read_config_word(struct pci_device *pci, unsigned int where,
                                       uint16_t *value) {
    *value = pci_read_config16(pci, where);
    return 0;
}
static inline __ipxe_nonnull(1,3) int pci_read_config_dword(struct pci_device *pci, unsigned int where,
                                        uint32_t *value) {
    *value = pci_read_config32(pci, where);
    return 0;
}
static inline __ipxe_nonnull(1) int pci_write_config_byte(struct pci_device *pci, unsigned int where,
                                        uint8_t value) {
    pci_write_config8(pci, where, value);
    return 0;
}
static inline __ipxe_nonnull(1) int pci_write_config_word(struct pci_device *pci, unsigned int where,
                                        uint16_t value) {
    pci_write_config16(pci, where, value);
    return 0;
}
static inline __ipxe_nonnull(1) int pci_write_config_dword(struct pci_device *pci, unsigned int where,
                                         uint32_t value) {
    pci_write_config32(pci, where, value);
    return 0;
}
unsigned int pci_find_capability(struct pci_device *pci, unsigned int cap) __ipxe_nonnull(1);
unsigned long pci_bar_start(struct pci_device *pci, unsigned int reg) __ipxe_nonnull(1);
unsigned long pci_bar_size(struct pci_device *pci, unsigned int reg) __ipxe_nonnull(1);

#endif
