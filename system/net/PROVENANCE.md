# Imported network drivers

Driver register definitions, descriptor layouts, PCI IDs and hardware sequences
come from iPXE commit `8a310fe62dba99269ce4e73e4f4b2f2ae9f8e83b`:
https://github.com/ipxe/ipxe/tree/8a310fe62dba99269ce4e73e4f4b2f2ae9f8e83b/src/drivers/net

The original notices remain in the imported implementation files. The project
selects GPL version 2 for GPL-2.0-or-later imports, except the Realtek, skge,
sky2 and tg3 drivers, which are GPL-2.0-only. New protocol and adaptation code
is GPL-2.0-only. The Marvell AQtion files remain BSD-2-Clause, which is
compatible with GPLv2 redistribution. No UBDL alternative, BSD 3c90x code or
firmware blobs are imported. `provenance.json` records the original source
hashes, not adapted-file hashes.

Local memtest86+ changes are marked with:

    /* memtest86+ adaptation: ... */

Relocation hardening keeps permanent network and driver state free of pointers
into the movable image. Driver operations, MII/NVS callbacks and timer callbacks
that would otherwise be cached are retained under `#if 0`; dispatch uses direct
calls or current-image tables resolved at each access. This includes the tg3
mailbox helpers, the Marvell A1/A2 table selector, and the Realtek direct PHY
helpers.

The streamlined branch contains only the re-imported driver layout. The old
flat driver implementations were removed and remain available on comparison
branches such as `networking-reference`.

The re-imported drivers use one hardware translation unit, or a small set of
backend units for multi-generation devices, plus a small memtest lifecycle shim:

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
  RTL8125/RTL8126 support uses compact vendor-derived EPHY/PHY tables, OCP/CSI
  access and the 8125 data path. RTL8127 copper support is adapted from Linux
  7.3.6 (`r8169` RTL_GIGA_MAC_VER_80 and the static `rtl8127a_1_hw_phy_config`
  sequence) with r8127-11.017.02 as the secondary reference. GPHY OCP page
  selection mirrors the Linux r8169 software page-tracking implementation; no
  firmware or vendor MAC/PHY MCU patch tables are loaded. Linux per-variant
  PHY sequences and firmware loading are not imported for RTL8125/RTL8126.
  The driver is GPL-2.0-only. Not imported: iPXE NVO/VPD, SPI bit-bashing,
  interrupts, VLAN/DAC/checksum offloads and dynamic RX buffers, and RTL8127
  SFP/fiber, RSS, TX no-close, PTP, MACsec and DASH. The port masks every
  interrupt source at open instead of importing the iPXE interrupt hook.
  RTL8139 is validated with QEMU; RTL8125/RTL8126/RTL8127 are build/hosted
  only.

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

* `drivers/intelx/intelx_hw.c/.h`, `intelx_memtest.c/.h`: Michael Brown's Intel
  10 Gigabit driver. Poll-only 82599/X540/X550/X552/X553 support with one
  TX/RX ring, standard descriptors and the upstream reset/MAC/link/DCA
  workarounds. The shared ring helpers come from the re-imported Intel
  hardware unit. Not imported: interrupts, native VLAN offload, DCA runtime
  use, advanced RX and VF paths.

* `drivers/bnxt/bnxt_hw.c/.h`, `bnxt_hsi.h`, `bnxt_memtest.c/.h`: Broadcom
  NetXtreme-C/E driver. Poll-only, one logical port, synchronous HWRM,
  BAR0/BAR2 mappings and upstream error recovery/link handling. RX/TX and
  firmware-response length/poll handling include the upstream hardening fixes.
  Includes BCM957604/BCM957602 (`14e4:1761`/`14e4:1762`) device ID support,
  classified as P7 like BCM957608. The HSI header is the upstream header;
  upstream's built-in `DBGC()`/`DBGC2()` debug calls are compiled out by the
  compatibility layer, and the removed custom debug header is not imported.
  Not imported: statistics contexts, NVM variable
  query, VLAN/checksum/RSS/TSO offloads, multiple queue/RSS configurations and
  firmware download. SR-IOV Virtual Functions are deliberately unsupported:
  their IDs and VF-only HWRM paths are compiled out behind `BNXT_VF_SUPPORT`
  (default 0), and VF IDs are rejected at match time.

* `drivers/marvell/aqc1xx_hw.c/.h`, `atl_hw.c/.h`, `atl2_hw.c/.h`,
  `marvell_memtest.c/.h`: Marvell's AQtion AQC1xx driver with Atlantic A1 and
  A2 backends. Poll-only, one 64-entry TX/RX ring pair, 16 posted RX buffers,
  A1 64 KiB and A2 256 KiB BARs, all 24 upstream iPXE PCI IDs, plus local AQC113CA/AQC116C additions and the corrected AQC115C label. Reset, MAC and
  link handling use the adapter-resident firmware mailbox; no firmware blob is
  downloaded. The A2 acknowledgement wait is locally bounded to 100 ms.
  Not imported: interrupts, additional queues, offload features and
  unsupported dynamic firmware loading.

Generic MII register definitions are imported as `ipxe/mii_regs.h`; the MII
helpers are `ipxe/mii.c` and `ipxe/mii.h` from the same pin.

Hosted register tests establish software behavior. QEMU and physical testing
must be reported separately; a PCI match does not imply hardware validation.
QEMU coverage currently exists for Intel e1000/e1000e and Realtek rtl8139;
RTL8125/RTL8126/RTL8127 are build/hosted only.
Preliminary physical coverage exists for sky2 on a Marvell 88E8055
(`11ab:4363` revision 13) in a Samsung R510/P510: link detection, interface
selection and MTLOG startup were verified. The first run exposed startup queue
loss caused by ARP retries before link-up; link-aware ARP and timestamped loss
reporting are now implemented. A fresh run from the folded build, including a
start with the cable disconnected, remains pending. tg3, skge, IntelX, bnxt and
Marvell have build/hosted coverage only; there is no QEMU model for AQtion.

The following is intentionally not imported: `bnx2` (requires the proprietary
`bnx2_fw.h` firmware blob).
