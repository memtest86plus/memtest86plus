// SPDX-License-Identifier: GPL-2.0-only

#ifndef NET_PCI_H
#define NET_PCI_H

#include "net_internal.h"

/* Configuration-space offsets used by the network core.  Register numbers
 * are named here rather than in system/pci.h so the networking code does not
 * grow that shared header for its own handful of accesses. */
#define PCI_COMMAND_REG  0x04
#define PCI_STATUS_REG   0x06
#define PCI_REVISION_REG 0x08
#define PCI_PROGIF_REG   0x09
#define PCI_CLASS_REG    0x0a
#define PCI_HEADER_REG   0x0e
#define PCI_CAP_PTR_REG  0x34
#define PCI_BAR_REG(i)   (0x10 + 4 * (i))

/* Maximum values accepted in a compact PCI selector. */
#define NET_PCI_DOMAIN_MAX   0xffffu
#define NET_PCI_BUS_MAX      0xffu
#define NET_PCI_DEVICE_MAX   0x1fu
#define NET_PCI_FUNCTION_MAX 7u
_Static_assert(NET_PCI_BUS_MAX <= UINT8_MAX &&
               NET_PCI_DEVICE_MAX <= UINT8_MAX &&
               NET_PCI_FUNCTION_MAX <= UINT8_MAX,
               "PCI selector limits fit net_identity_t bytes");

/* Programming interface of a PCI-to-PCI bridge. */
#define PCI_PROGIF_SUBTRACTIVE 0x01

/* Command-register bits. */
#define PCI_COMMAND_IO           0x0001
#define PCI_COMMAND_MEMORY       0x0002
#define PCI_COMMAND_MASTER       0x0004
#define PCI_COMMAND_MWI          0x0010
#define PCI_COMMAND_INTX_DISABLE 0x0400
#define PCI_COMMAND_ACTIVE_MASK  (PCI_COMMAND_IO | PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER)
#define PCI_COMMAND_DISABLE_MASK (PCI_COMMAND_ACTIVE_MASK | PCI_COMMAND_MWI)

/* BAR sizing and the D3-to-D0 settling delay. */
#define PCI_BAR_TYPE_MASK  0x00000003
#define PCI_BAR_TYPE_64    0x00000002
#define PCI_BAR_ALIGN_MASK (~UINT32_C(15))
#define PCI_BAR_UPPER_MASK UINT64_C(0xffffffff00000000)
#define PCI_PM_D0_DELAY_US 10000

typedef struct {
    net_identity_t id;
    uint16_t vendor, device;
    uint8_t revision, driver;
} net_controller_t;

_Static_assert(NET_MAX_CONTROLLERS <= 32, "controller selection fits in uint32_t");

typedef struct {
    uint64_t base, size;
    uint8_t index;
    bool prefetch;
} net_bar_t;

#define NET_PCI_BAR_COUNT 6
/* Real devices expose fewer than ten capabilities; 32 bounds a malformed
 * chain without constraining anything a conforming device needs. */
#define NET_PCI_CAP_COUNT 32
/* Only PM, MSI, MSI-X and PCIe capabilities are retained for runtime use;
 * keep a small spare capacity for malformed duplicate chains. */
#define NET_PCI_STORED_CAPS 8

typedef struct {
    uint8_t offset, base, kind;
    uint16_t control;
} net_pci_cap_t;

typedef struct {
    /* bars[] needs 8-byte alignment; placing it first removes the padding
     * that the smaller scalar members would otherwise introduce. */
    net_bar_t bars[NET_PCI_BAR_COUNT];
    net_controller_t controller;
    uint16_t command;
    uint8_t bar_count, cap_count;
    net_pci_cap_t caps[NET_PCI_STORED_CAPS];
} net_pci_resources_t;

/* Runtime resources plus the original BAR values and failure reason needed
 * only while preparing or releasing a controller. */
typedef struct {
    net_pci_resources_t resources;
    uint32_t original_bar[NET_PCI_BAR_COUNT];
    uint8_t reason; /* net_prepare_reason_t, why validation stopped */
} net_pci_prepare_t;

bool net_pci_prepare(const net_controller_t *controller, net_pci_prepare_t *resources);
void net_pci_release(const net_pci_prepare_t *resources);
void net_pci_disable(const net_identity_t *id);
void net_prepare(void);

size_t net_pci_discover(net_controller_t *controllers, size_t capacity);
size_t net_pci_select_device(const net_controller_t *controllers, size_t count,
                             unsigned device_index, unsigned function_index,
                             uint32_t used);
net_driver_t net_driver_match(uint16_t vendor, uint16_t device);

#endif
