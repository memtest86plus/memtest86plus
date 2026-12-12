# Imported network drivers

Driver register definitions, descriptor layouts, PCI IDs and hardware sequences
come from iPXE commit `1fa3091dce0609b90e7b79fa16b57b1d11e6b7bd`:
https://github.com/ipxe/ipxe/tree/1fa3091dce0609b90e7b79fa16b57b1d11e6b7bd/src/drivers/net

The original notices remain in the imported implementation files. The project
selects GPL version 2 for GPL-2.0-or-later imports, except the Realtek, skge,
sky2 and tg3 drivers, which are GPL-2.0-only. New protocol and adaptation code
is GPL-2.0-only. No UBDL alternative, BSD 3c90x code or firmware blobs are
imported.
`provenance.json` records the original source hashes, not adapted-file hashes.

Local memtest86+ changes are marked with:

    /* memtest86+ adaptation: ... */

Relocation hardening keeps permanent network and driver state free of pointers
into the movable image. Driver operations and MII/NVS callbacks that would
otherwise be cached are retained under `#if 0`; dispatch uses direct calls or
current-image tables resolved at each access. This includes the tg3 mailbox
helpers and the Realtek direct PHY helpers.

The streamlined branch contains only the re-imported driver layout. The old
flat driver implementations were removed and remain available on comparison
branches such as `networking-reference`.

The re-imported drivers use one hardware translation unit plus a small memtest
lifecycle shim:

    system/net/drivers/<driver>/<driver>_hw.c/.h
    system/net/drivers/<driver>/<driver>_memtest.c/.h

`<driver>_memtest.c` includes `<driver>_hw.c`, the hardware functions are
internal, and the build links only the memtest object plus the shared
`system/net/ipxe/` compatibility layer.

* `drivers/intel/intel_hw.c/.h`, `intel_memtest.c/.h`: Michael Brown's Intel
  driver. Poll-only e1000/e1000e, standard descriptors, 16 TX and 16 RX
  descriptors, 8 RX buffers posted. The QEMU e1000 receive-flush quirk is
  applied only to QEMU's PCI subsystem ID. Retained: reset, MAC fetch, PBS/PBA,
  I210 packet sizes, I219 reset/PHY/ASDE quirks and the VMware receive
  workaround. Not imported: interrupts, virtual-function mailboxes, VLAN
  handling, profilers, EEPROM writes and the 10G VF path.

* `drivers/realtek/realtek_hw.c/.h`, `realtek_memtest.c/.h`: Michael Brown's
  Realtek driver. Both legacy RTL8139 receive-buffer mode and C+/8169
  descriptor mode are retained with four TX/RX slots. EEPROM MAC access uses
  the read-only 93C46/93C56 helper; PHY access uses the local MII helpers.
  CRC subtraction, length validation and ownership barriers precede handoff.
  Not imported: iPXE NVO/VPD, SPI bit-bashing, interrupts, VLAN/DAC/checksum
  offloads and dynamic RX buffers. The port masks every interrupt source at
  open instead of importing the iPXE interrupt hook. Validated with QEMU
  `rtl8139`.

* `drivers/skge/skge_hw.c/.h`, `skge_memtest.c/.h`: Stephen Hemminger's Marvell
  Yukon/SysKonnect driver as adapted for iPXE. Port 0 is exposed. Upstream
  TX/RX rings, PHY setup, link handling and MAC programming are retained. Not
  imported: port 1, interrupt-driven operation, checksum/VLAN offloads,
  jumbo frames and power management.

* `drivers/tg3/tg3_core.c`, `tg3_hw.c`, `tg3_phy.c`, `tg3.h`: David S. Miller,
  Jeff Garzik, Sun and Broadcom's GPLv2 hardware/PHY code. Upstream fixed
  512-entry TX, standard RX and return RX rings are retained. The BCM5701 A0
  firmware fix remains excluded; no downloaded firmware is provided. The
  upstream DMA self-test, NVRAM read fallback, PHY setup and link handling are
  retained. Not imported: jumbo rings/frames, TSO, RSS, checksum/VLAN offloads,
  interrupt handling (MSI/MSI-X are explicitly disabled at claim time),
  coalescing, WoL/LED/APE and NVRAM update paths.

* `drivers/sky2/sky2_hw.c/.h`, `sky2_memtest.c/.h`: Stephen Hemminger's Marvell
  Yukon-2 driver as adapted for iPXE by Joshua Oreman. Port 0 is exposed.
  Upstream TX/RX/status rings, PHY setup, link polling and status-ring
  completion are retained. Not imported: port 1, interrupts, checksum/VLAN/RSS/
  jumbo offloads, WoL/LED/power-management and DMI reporting.

Generic MII register definitions are imported as `ipxe/mii_regs.h`; the MII
helpers are `ipxe/mii.c` and `ipxe/mii.h` from the same pin.

Hosted register tests establish software behavior. QEMU and physical testing
must be reported separately; a PCI match does not imply hardware validation.
QEMU coverage currently exists for Intel e1000/e1000e and Realtek rtl8139.
Preliminary physical coverage exists for sky2 on a Marvell 88E8055
(`11ab:4363` revision 13) in a Samsung R510/P510: link detection, interface
selection and MTLOG startup were verified. The first run exposed startup queue
loss caused by ARP retries before link-up; link-aware ARP and timestamped loss
reporting are now implemented. A fresh run from the folded build, including a
start with the cable disconnected, remains pending. tg3 and skge have
build/hosted coverage only.
