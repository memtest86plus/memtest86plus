// SPDX-License-Identifier: GPL-2.0
//
// Sends log lines over UDP. The cards are handled by the drivers in netdrv_*.c.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "heap.h"
#include "pci.h"
#include "vmem.h"

#include "string.h"
#include "unistd.h"

#include "netdrv.h"
#include "netlog.h"

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

#define UDP_PORT        6580

#define SLOT_SIZE       768
#define MIN_FRAME       60

#define MMIO_SIZE       0x20000         // the largest register space a driver needs

//------------------------------------------------------------------------------
// Private Variables
//------------------------------------------------------------------------------

static char             config[128] = "";

static uint8_t          own_mac[6], own_ip[4], hop_mac[6], dest_ip[4], vlan[2];
static size_t           tag_offset = 0;     // no pointer, the program relocates itself

static int              driver = -1;        // index into the list below
static uintptr_t        dma_page = 0;
static unsigned int     next_slot = 0;
static bool             running = false;
static unsigned int     num_sent = 0;

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static bool parse_hex(const char **str, uint8_t *out, int num_bytes)
{
    for (int i = 0; i < 2 * num_bytes; i++) {
        char c = *(*str)++;
        int digit = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (digit < 0) return false;
        out[i / 2] = (out[i / 2] << 4) | digit;
    }
    return *(*str)++ == ',';
}

// The switch keeps this independent of the program's load address.
static const netdrv_t *get_driver(int index)
{
    switch (index) {
      case 0:  return &netdrv_realtek;
      default: return 0;
    }
}

// The card can only read our packets if every bridge above it forwards its accesses.
static void enable_bridges(int bus)
{
    for (int up = 0; up < bus; up++) {
        for (int dev = 0; dev < PCI_MAX_DEV; dev++) {
            for (int func = 0; func < PCI_MAX_FUNC; func++) {
                if (pci_config_read16(up, dev, func, 0) == 0xffff) {
                    if (func == 0) break;
                    continue;
                }
                uint8_t type = pci_config_read8(up, dev, func, 0x0e);
                if ((type & 0x7f) == 1 && pci_config_read8(up, dev, func, 0x19) <= bus && pci_config_read8(up, dev, func, 0x1a) >= bus) {
                    pci_config_write16(up, dev, func, 4, pci_config_read16(up, dev, func, 4) | 0x0006);
                }
                if (func == 0 && !(type & 0x80)) break;
            }
        }
    }
}

static bool start_driver(int bus, int dev, int func, uint16_t device_id)
{
    for (int bar = 0x10; bar < 0x28; bar += 4) {
        uint32_t low = pci_config_read32(bus, dev, func, bar);
        if (low == 0 || (low & 1)) continue;        // unused or I/O space
        uint64_t base = low & ~0xfU;
        if ((low & 6) == 4) base |= (uint64_t)pci_config_read32(bus, dev, func, bar + 4) << 32;

        enable_bridges(bus);
        // Memory space and bus master on, interrupts off.
        pci_config_write16(bus, dev, func, 4, pci_config_read16(bus, dev, func, 4) | 0x0406);

        uintptr_t mmio = map_region(base, MMIO_SIZE, false);
        return mmio != 0 && get_driver(driver)->init(device_id, mmio, dma_page);
    }
    return false;
}

static bool find_and_start_nic(void)
{
    for (int bus = 0; bus < PCI_MAX_BUS; bus++) {
        for (int dev = 0; dev < PCI_MAX_DEV; dev++) {
            for (int func = 0; func < PCI_MAX_FUNC; func++) {
                uint32_t id = pci_config_read32(bus, dev, func, 0);
                if (func == 0 && (id & 0xffff) == 0xffff) break;
                uint32_t class_rev = pci_config_read32(bus, dev, func, 8);
                if ((id & 0xffff) != 0xffff && (class_rev >> 16) == 0x0200) {
                    for (driver = 0; get_driver(driver) != 0; driver++) {
                        if (get_driver(driver)->match(id, id >> 16, class_rev)) {
                            return start_driver(bus, dev, func, id >> 16);
                        }
                    }
                }
                if (func == 0 && !(pci_config_read8(bus, dev, func, 0x0e) & 0x80)) break;
            }
        }
    }
    driver = -1;
    return false;
}

static uint8_t *put(uint8_t *pos, const void *data, size_t size)
{
    memcpy(pos, data, size);
    return pos + size;
}

static uint8_t *put16(uint8_t *pos, unsigned int val)
{
    *pos++ = val >> 8;
    *pos++ = val;
    return pos;
}

static uint8_t *put_text(uint8_t *pos, const uint8_t *end, const char *text)
{
    while (*text != '\0' && pos < end) *pos++ = *text++;
    return pos;
}

static int build_frame(uint8_t *frame, const char *line)
{
    uint8_t *pos = put(frame, hop_mac, 6);
    pos = put(pos, own_mac, 6);
    if (vlan[0] | vlan[1]) {
        pos = put16(pos, 0x8100);
        pos = put(pos, vlan, 2);
    }
    pos = put16(pos, 0x0800);

    uint8_t *ip = pos, *udp = ip + 20;
    pos = put_text(udp + 8, frame + SLOT_SIZE, config + tag_offset);
    pos = put_text(pos, frame + SLOT_SIZE, " ");
    pos = put_text(pos, frame + SLOT_SIZE, line);

    put16(ip,      0x4500);
    put16(ip +  2, pos - ip);
    put16(ip +  4, num_sent);           // identification
    put16(ip +  6, 0x4000);             // don't fragment
    put16(ip +  8, 0x4011);             // TTL 64, UDP
    put16(ip + 10, 0);
    put(ip + 12, own_ip, 4);
    put(ip + 16, dest_ip, 4);
    uint32_t sum = 0;
    for (int i = 0; i < 20; i += 2) sum += (ip[i] << 8) | ip[i + 1];
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    put16(ip + 10, ~sum);

    put16(udp,     UDP_PORT);
    put16(udp + 2, UDP_PORT);
    put16(udp + 4, pos - udp);
    put16(udp + 6, 0);                  // no checksum

    while (pos < frame + MIN_FRAME) *pos++ = 0;
    return pos - frame;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void netlog_configure(const char *params)
{
    size_t i = 0;
    while (params[i] != '\0' && i < sizeof(config) - 1) {
        config[i] = params[i];
        i++;
    }
    config[i] = '\0';
}

void netlog_start(void)
{
    if (config[0] == '\0' || running) return;

    const char *pos = config;
    if (!parse_hex(&pos, own_mac, 6) || !parse_hex(&pos, own_ip, 4) || !parse_hex(&pos, hop_mac, 6)
        || !parse_hex(&pos, dest_ip, 4) || !parse_hex(&pos, vlan, 2)) return;
    tag_offset = pos - config;

    dma_page = heap_alloc(HEAP_TYPE_LM_1, 4096, 4096);
    if (dma_page == 0) return;
    memset((void *)dma_page, 0, 4096);

    running = find_and_start_nic();
}

bool netlog_is_running(void)
{
    return running;
}

void netlog_send(const char *line)
{
    if (!running) return;

    const netdrv_t *drv = get_driver(driver);
    if (drv->slot_busy(next_slot) || !drv->link_is_up()) return;
    uintptr_t frame = dma_page + NETDRV_RING_SIZE + next_slot * SLOT_SIZE;
    if (drv->send(next_slot, frame, build_frame((uint8_t *)frame, line))) {
        // Some cards miss a request that follows the previous one too closely (see the TxPoll hack in Linux r8169).
        for (int tries = 20; drv->slot_busy(next_slot) && tries > 0; tries--) {
            usleep(50);
            if (drv->slot_busy(next_slot)) drv->kick();
        }
        next_slot = (next_slot + 1) % NETDRV_SLOTS;
        num_sent++;
    }
}

void netlog_stop(void)
{
    if (!running) return;
    running = false;
    const netdrv_t *drv = get_driver(driver);
    for (int i = 0; i < NETDRV_SLOTS; i++) {
        for (int tries = 20; drv->slot_busy(i) && tries > 0; tries--) {
            drv->kick();
            usleep(1000);
        }
    }
    usleep(1000);
    drv->stop();
}
