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
  driver. Poll-only e1000/e1000e/igb, standard and advanced descriptors, 16 TX
  and 16 RX descriptors, 8 RX buffers posted. The QEMU e1000 receive-flush
  quirk is applied only to QEMU's PCI subsystem ID. Retained: reset, MAC fetch,
  PBS/PBA, I210 packet sizes, I219 reset/PHY/ASDE quirks, VMware receive
  workaround and the 82576 MDIC autonegotiation workaround.
  Physical validation covers 82571EB/82571GB (`8086:105e` revision 06) in an
  HP ProLiant DL560 Gen9 using build `f8dae8b`; build `e70fd35` also
  completed a full first pass with zero errors on that system. Build
  `e70fd35` additionally ran i350-T4 (`8086:1521` revision 01) and 82574L
  (`8086:10d3` revision 00) simultaneously in an ASUSTeK M4A78LT-M-LE and
  completed a full first pass with zero errors; the relocation-safe dispatch
  no longer triggers the previous GPF. Build `d3b1f0c` completed a full first
  pass with 82579LM (`8086:1502` revision 04) in an HP 1588h. Build `dba8310`
  brought up 82580 (`8086:150e` revision 01) in an ASUS KGPX-Q32-QDR-1U with
  firmware IOMMU enabled; its full pass remains pending.
  Not imported: interrupts, virtual-function mailboxes, VLAN handling,
  profilers, EEPROM writes and the 10G VF path.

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
  RTL8139 is validated with QEMU and physical legacy-mode RTL8139C hardware.
  Build `9870ad4` completed a full
  first pass with zero errors for RTL8126 (`10ec:8126` revision 01,
  `41:00.0`) in an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4,
  262016 MiB RAM); the link was up and the diagnostic snapshot was emitted.
  The first physical RTL8127 test, using build `48b5517` on an ASUSTeK
  M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB RAM), selected
  `10ec:8127` revision 05 at `02:00.0` and emitted its diagnostic snapshot
  `00500206,81270005,6f900f80,40c2efcf,f0900080,00900001,dfe92700,00000000,dfe92800,00000000,00000000,00000004,3e0b861c,0004c31f,20204000,0000203f`.
  It reported `selected=1 state=2 link=0` and never emitted `netlinkup`
  through the end of the captured log at 154.9 s. The switch port's speed
  LED indicated a 1 Gbps link, but the RTL8127-side link LEDs were not
  observed to light. MTLOG was received through the BCM5722
  (`14e4:165a` revision 00, `03:00.0`, tg3), which linked at 4.0 s; a skge
  target linked at 106.2 s. Build `382023b`, which adds GPHY OCP page
  tracking, completed a full first pass with zero errors for the same
  `10ec:8127` revision 05 at `02:00.0`
  (`ts=1070.8 ev=pass_end pass=0 errors=0 status=pass`); its initial
  diagnostic snapshot was
  `00500206,81270005,6f900f80,4c02efcf,f0800088,00900001,dfe92700,00000000,dfe92800,00000000,00000000,00000004,3e0b861c,0004c31f,20201000,0000203f`.
  MTLOG was received through the RTL8127, BCM5722 and skge (`1148:4320`
  revision 18, `05:07.0`) targets with matching streams. After an Esc warm
  reboot, RTL8127 re-established link and pass 0 also completed with zero
  errors (`ts=1071.6 ev=pass_end pass=0 errors=0 status=pass`); all three
  NICs produced identical output, and pass 1 then started.
  A full first pass completed with zero errors for RTL8168
  (`10ec:8168` revision 06) in an ASUSTeK N53SV (Intel Core i7-2670QM,
  16 GiB RAM) using build `fdfabd8`. A later full first pass on the same
  N53SV using a `d78d6fb`-based build with the RX descriptor validation fix
  also completed with zero errors. Build `9f622f8` completed a simultaneous
  two-target pass 0 with RTL8168 (`10ec:8168` revision 02) in an ASUSTeK
  M4A78LT-M-LE. Build `96cb923` also ran an RTL8111F (`10ec:8168`
  revision 07, `02:00.0`) and BCM5722 (`14e4:165a` revision 00, `03:00.0`)
  simultaneously on the same board under BIOS boot. Tests 0-7 completed with
  zero errors and test 8 reached 69% of pass 0 before the run was stopped; a
  complete pass remains pending. The BCM5722 linked at 4.1 s. Intentional
  cable pulls produced link down/up events on the RTL8111F at 288.4/303.0 s
  and 339.1/361.8 s, and on the BCM5722 at 390.1/412.8 s and 431.2/455.2 s;
  both links recovered and testing continued. Build `e70fd35` also completed
  simultaneous full first passes with DGE-528T (`1186:4300` revision 10),
  Netgear GA311 rev A1 (RTL8169S,
  `10ec:8169` revision 10), and generic RTL8139D (`10ec:8139` revision 10)
  plus NW-100 (RTL8169SC, `10ec:8169` revision 10).

* `drivers/skge/skge_hw.c/.h`, `skge_memtest.c/.h`: Stephen Hemminger's Marvell
  Yukon/SysKonnect driver as adapted for iPXE. Port 0 is exposed. Upstream
  TX/RX rings, PHY setup, link handling and MAC programming are retained.
  Build `e70fd35` validated SK-9521 (`1148:4320` revision 18) in a simultaneous
  full first pass with DGE-528T, and DGE-530T (`1186:4b01` revision 11) in a
  simultaneous full first pass with Netgear GA311 rev A1. Not imported: port 1,
  interrupt-driven operation, checksum/VLAN offloads, jumbo frames and power
  management.

* `drivers/tg3/tg3_core.c`, `tg3_hw.c`, `tg3_phy.c`, `tg3.h`: David S. Miller,
  Jeff Garzik, Sun and Broadcom's GPLv2 hardware/PHY code. Upstream fixed
  512-entry TX, standard RX and return RX rings are retained. The BCM5701 A0
  firmware fix remains excluded; no downloaded firmware is provided. The
  upstream DMA self-test, NVRAM read fallback, PHY setup and link handling are
  retained. Physical validation covers BCM5719 (`14e4:1657` revision 01) in
  an HP ProLiant DL560 Gen9 using build `f8dae8b`; build `e70fd35` also
  completed a full first pass with zero errors on that system. Build `9f622f8`
  also validated BCM5722 (`14e4:165a` revision 00) in an ASUSTeK M4A78LT-M-LE
  in a simultaneous two-target run with RTL8168; its initial `link=0`
  resolved shortly after startup and both receivers matched. Build `e70fd35`
  also completed a simultaneous full first pass with BCM5751 (`14e4:1677`
  revision 21) and i350-T4; the BCM5751 initially reported `link=0` and linked
  shortly afterwards. Preliminary physical coverage exists for a BCM5764M
  (`14e4:1684` revision 10) in an HP 0B4Ch, where interface selection and
  MTLOG startup were verified; a full pass remains pending.
  Not imported: jumbo rings/frames, TSO, RSS, checksum/VLAN offloads,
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
  Memtest86+ also adds a `NET_RX=0` BCM57416-only TX-only HWRM sequence: it
  reserves only completion/TX/stat resources and omits RX ring, ring-group,
  VNIC, L2-filter and RX-buffer setup. All other bnxt IDs remain restricted
  to `NET_RX=1` full RX bring-up. Build `5fb69441` completed a full native first
  pass with zero errors using this TX-only path on a BCM57416 in an HP ProLiant
  DL380 Gen9.
  Not imported: statistics contexts, NVM variable
  query, VLAN/checksum/RSS/TSO offloads, multiple queue/RSS configurations and
  firmware download. SR-IOV Virtual Functions are deliberately unsupported:
  their IDs and VF-only HWRM paths are compiled out behind `BNXT_VF_SUPPORT`
  (default 0), and VF IDs are rejected at match time.

* `drivers/marvell/aqc1xx_hw.c/.h`, `atl_hw.c/.h`, `atl2_hw.c/.h`,
  `marvell_memtest.c/.h`: Marvell's AQtion AQC1xx driver with Atlantic A1 and
  A2 backends. Poll-only, one 64-entry TX/RX ring pair, 16 posted RX buffers,
  A1 64 KiB and A2 256 KiB BARs, and all 24 upstream PCI IDs. Reset, MAC and
  link handling use the adapter-resident firmware mailbox; no firmware blob is
  downloaded. The A2 acknowledgement wait is locally bounded to 100 ms.
  Build `9870ad4` selected AQC107 (`1d6a:87b1` revision 02, `47:00.0`) and
  AQC113 (`1d6a:04c0` revision 03, `4a:00.0`) simultaneously in an HP
  ProLiant DL560 Gen9. Both emitted diagnostic snapshots and handled their
  initial link-up after cable insertion at 25.4 s and 30.0 s, but then ceased
  transmitting packets within 30 s of link-up; a packet capture confirmed no
  further ARP output. That run did not complete a pass. A later three-target run
  with build `382023b` on the same DL560 Gen9 selected AQC107, AQC113 and
  tg3 (`14e4:1657` revision 01, `03:00.0`). AQC107 and tg3 reported `link=1`
  at 4.0 s; AQC113 initially reported `link=0`, then logged
  `ts=7.2 ev=netlinkup pci=0000:4a:00.0 id=1d6a:04c0 driver=marvell port=0
  link_ms=7248`. MTLOG was still trickling from AQC113, the last-started
  interface, immediately before that record; all MTLOG output stopped after it
  on every target, including tg3, and packet capture showed no further ARP
  output. The memory test continued on screen. The run was stopped after
  several minutes and Esc rebooted normally. The AQC107 diagnostic snapshot was
  `00000201,00000000,03010056,0000010a,6ae30800,00000000,6ae30c00,00000000,00000000,00100000,00000000,00000000,00000000,00000000,00000000,00000000`;
  AQC113 was
  `00000302,00000000,00790001,c5010000,6ae19800,00000000,6ae19c00,00000000,00000000,00100000,00000000,00000000,00000000,00000000,00000000,00000000`.
  The all-target stop was caused by the single shared iPXE allocation context:
  all iPXE-backed drivers used whichever interface started last. Build
  `b665fa4` (`9.10.b665fa4`) replaced it with compact per-interface contexts.
  A three-target run on the same DL560 Gen9 with tg3 BCM5719, AQC107 and AQC113
  selected simultaneously then completed a full first pass lasting about 31
  minutes; AQC113 logged
  `ts=7.2 ev=netlinkup pci=0000:4a:00.0 id=1d6a:04c0 driver=marvell port=0
  link_ms=7266`, MTLOG remained continuous through every test, and
  `ts=1873.5 ev=pass_end pass=0 errors=0 status=pass` was followed by pass 1.
  A later four-target run with build `b665fa4` (RTC 2026-12-01 15:40:40)
  selected Intel 82571EB/82571GB (`8086:105e` revision 06, `07:00.0`), RTL8126
  (`10ec:8126` revision 01, `41:00.0`), AQC107 and AQC113 simultaneously; tg3
  was present but not selected. Intel and RTL8126 linked at 4.0 s, AQC107 at
  `link_ms=4519`, and AQC113 at `link_ms=7052`. MTLOG remained continuous and
  consistent across all four targets, and
  `ts=1873.8 ev=pass_end pass=0 errors=0 status=pass` was followed by pass 1.
  No further AQC TX completion or link changes are needed for this failure.
  A later four-target run with build `25d74d7` (`9.10.25d74d7`, RTC
  2026-12-02 20:45:21) repeated the Intel 82571EB/82571GB, RTL8126, AQC107 and
  AQC113 selection on the same DL560 Gen9; tg3 was present but not selected.
  Intel, RTL8126 and AQC107 reported `link=1` at 4.1 s, AQC113 logged
  `netlinkup` at `link_ms=7090`, MTLOG remained continuous, and
  `ts=1873.5 ev=pass_end pass=0 errors=0 status=pass` was followed by pass 1.
  The run was manually stopped at 23% of pass 1 (`ts=3263.0`, test 6 at 64%)
  after it had outlived its usefulness.
  Not imported: interrupts, additional queues, offload features and
  unsupported dynamic firmware loading.

Generic MII register definitions are imported as `ipxe/mii_regs.h`; the MII
helpers are `ipxe/mii.c` and `ipxe/mii.h` from the same pin.

Hosted register tests establish software behavior. QEMU and physical testing
must be reported separately; a PCI match does not imply hardware validation.
QEMU coverage currently exists for Intel e1000/e1000e/igb and Realtek rtl8139;
RTL8125 received its first physical validation in build `74c7910`. Build
`9870ad4` completed a full first pass with zero errors for RTL8126 (`10ec:8126` revision 01, `41:00.0`) in an
HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4, 262016 MiB RAM); the link was
up and the diagnostic snapshot was emitted. The first physical RTL8127 test
with build `48b5517` on an ASUSTeK M4A78LT-M-LE selected `10ec:8127`
revision 05 at `02:00.0`, but reported `link=0` through 154.9 s. Build
`382023b`, which adds GPHY OCP page tracking, completed a full first pass
with zero errors for the same adapter
(`ts=1070.8 ev=pass_end pass=0 errors=0 status=pass`); the link was up, and
MTLOG was received through RTL8127, BCM5722 and skge with matching streams.
A warm reboot re-established the RTL8127 link and completed pass 0 with zero
errors (`ts=1071.6 ev=pass_end pass=0 errors=0 status=pass`); all three NICs
produced identical output, and pass 1 then started.
Physical coverage exists for sky2 on a Marvell 88E8055 (`11ab:4363` revision
13) in a Samsung R510/P510. The first run exposed startup queue loss caused by
ARP retries before link-up; link-aware ARP and timestamped loss reporting are
now implemented. A control run at `fdfabd8` remained operational for over one
minute. A later cable-disconnected start lost two records as expected and
reported a timestamped `net_loss`. Build `575fce6` (RTC 2026-12-04 11:53:03)
on the same Samsung R510/P510 (Intel Core2 Duo T6400, 4091 MiB RAM, DDR2-800)
selected `11ab:4363` revision 13 at `06:00.0`, linked at 3.3 s, emitted its
diagnostic snapshot
`b4033101,0000008c,00010000,00140000,00000400,bf88c000,bf88d000,bf88a000,00000000,ffffff01,00000300,000000ff,00000000,bf88e010,a603964a,00ff2820`,
and completed a full first pass with zero errors
(`ts=1807.4 ev=pass_end pass=0 errors=0 status=pass`); pass 1 then started.

Build `a65bf66` (version string `9.10.a65bf66`, code commit `a5d3984`,
RTC 2026-12-06 22:25:13) repeated the full first pass on the same Samsung
R510/P510 through `11ab:4363` revision 13 at `06:00.0`; MTLOG remained
continuous and `ts=1807.2 ev=pass_end pass=0 errors=0 status=pass` was
followed by pass 1.
Physical coverage also includes RTL8168 (`10ec:8168` revision 06) in an
ASUSTeK N53SV, which completed a full first pass with zero errors, and Intel
82571EB/82571GB (`8086:105e` revision 06) plus Broadcom BCM5719
(`14e4:1657` revision 01) in an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4,
262016 MiB RAM) using build `f8dae8b`; two targets produced matching MTLOG
output for over six minutes, and build `e70fd35` completed a full first pass
with zero errors on the same system. Build `d3b1f0c` also completed a full
first pass with 82579LM rev 04 in an HP 1588h. Build `9f622f8` also completed a
simultaneous RTL8168 rev 02 / BCM5722 rev 00 pass 0 with matching receiver output on an
ASUSTeK M4A78LT-M-LE. Build `e70fd35` ran i350-T4 rev 01 and 82574L rev 00
simultaneously on the same board and completed a full first pass with zero
errors, without the earlier GPF. Build `e70fd35` also completed simultaneous
SK-9521 rev 18 / DGE-528T rev 10 and DGE-530T rev 11 / GA311 rev A1 full first
passes with zero errors on the same board, as did a generic RTL8139D rev 10 /
NW-100 RTL8169SC rev 10 pair. Build `e70fd35` also completed an i350-T4 rev 01
/ BCM5751 rev 21 full first pass on the same board. Build `dba8310` started
82580 networking on an ASUS KGPX-Q32-QDR-1U with firmware IOMMU enabled;
a full pass remains pending. Preliminary physical coverage also exists for a
Broadcom BCM5764M
(`14e4:1684` revision 10) in an HP 0B4Ch, where interface selection and MTLOG
startup were verified; a full pass remains pending. Build `9870ad4` selected
AQC107 (`1d6a:87b1` revision 02, `47:00.0`) and AQC113 (`1d6a:04c0`
revision 03, `4a:00.0`) simultaneously in an HP ProLiant DL560 Gen9. Both
emitted diagnostic snapshots and handled their initial link-up at 25.4 s and
30.0 s, but stopped transmitting packets within 30 s of link-up; packet capture
showed no further ARP output. That run did not complete a pass. Build `382023b`
selected AQC107, AQC113 and tg3 on the same system; AQC107 and tg3 linked at
4.0 s, AQC113 logged `netlinkup` at `link_ms=7248`, and all MTLOG output then
stopped on every target. The memory test continued, packet capture showed no
further ARP output, and Esc rebooted normally. Build `b665fa4` replaced the
shared iPXE context; three- and four-target reruns completed full first passes
(`ts=1873.5` and `ts=1873.8`, respectively, both
`pass=0 errors=0 status=pass`). The four-target run selected Intel
82571EB/82571GB, RTL8126, AQC107 and AQC113; tg3 was present but not selected.
A later four-target run with build `25d74d7` repeated that selection and
completed pass 0 (`ts=1873.5 ev=pass_end pass=0 errors=0 status=pass`) before
being manually stopped at 23% of pass 1.
Build `f968f42` (`9.10.f968f42`, RTC 2026-12-07 17:05:55) completed two
full passes on a PowerEdge R730 (Dell 0H21J3) with BCM57416 (`14e4:16d8`
revision 01, `01:00.0`) and BCM5720 (`14e4:165f` revision 00, `05:00.0`)
selected simultaneously; both receivers saw matching MTLOG streams and both
`pass_end` records reported `errors=0 status=pass` (`ts=2358.9` and
`ts=9512.6`), with `lost=0` throughout. The same build validated the bnxt
arena sizing fix: the first snapshot reported `rx.iob_cnt=8` and the TX/RX
counters advanced through the passes.
Build `e1a66bc` (`9.10.e1a66bc`) ran a focused soak on a PowerEdge R730xd
(Dell 072T6D) with the i350 (`8086:1521` revision 01, `01:00.0`) and X550
(`8086:1563` revision 01, `02:00.0`) selected together, with only tests 3
and 10 enabled. Both receivers reported real-time progress for more than
4700 s, with no test-time pile-ups. The fix keeps a used ARP entry alive
instead of expiring it 60 s after the last reply, which had stalled the
X550 log queue during long quiet phases.
IntelX now has full-pass physical coverage with 82599 and X540-AT2 as recorded
below; tg3, bnxt and Marvell have physical coverage as noted above, but
no QEMU model for AQtion.
A later four-target run with build `8d937ce` (`9.10.8d937ce`, RTC 2026-12-04
00:39:13) on an ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB RAM)
selected `10ec:8127` revision 05 at `02:00.0`, `14e4:165a` revision 00 at
`03:00.0`, `1186:4300` revision 10 at `05:06.0`, and `1148:4320` revision 18
at `05:07.0`; tg3 linked at 4.0 s, the other three linked at 3.3 s. MTLOG
remained continuous across all four targets,
`ts=1070.9 ev=pass_end pass=0 errors=0 status=pass` was followed by pass 1
with no crashes or network output interruptions.
A later four-target run with build `575fce6` (RTC 2026-12-04 13:27:36) on the
same ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB DDR3-1333 ECC RAM)
selected the same adapters: `10ec:8127` revision 05 at `02:00.0`, `14e4:165a`
revision 00 at `03:00.0`, `1186:4300` revision 10 at `05:06.0`, and
`1148:4320` revision 18 at `05:07.0`. RTL8127, RTL8169SC and skge linked at
3.3 s; tg3 logged `netlinkup` at `link_ms=4011`. MTLOG remained continuous
through four completed passes with zero errors; pass 0 ended at `ts=1070.5`,
pass 1 at `ts=4223.1`, and pass 3 at `ts=10528.9`, with pass 4 starting
immediately and no crashes or network output interruptions.
A later four-target run with build `575fce6` (RTC 2026-12-04 15:36:59) on an
HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4, 262016 MiB RAM, DDR4-2397)
selected Intel 82571EB/82571GB (`8086:105e` revision 06 at `07:00.0`), RTL8126
(`10ec:8126` revision 01 at `41:00.0`), AQC107 (`1d6a:87b1` revision 02 at
`47:00.0`) and AQC113 (`1d6a:04c0` revision 03 at `4a:00.0`); tg3 was present
but not selected. Intel, RTL8126 and AQC107 linked at 4.1 s, while AQC113
logged `netlinkup` at `link_ms=7186`. MTLOG remained continuous with four test
contexts (`jobs=4/4`); pass 0 completed with zero errors at
`ts=1873.3 ev=pass_end pass=0 errors=0 status=pass`; pass 1 then reached 23%
completion (test 6 at 64%) at `ts=3262.2`, without crashes or network output
interruptions.
A later four-target run with build `575fce6` (RTC 2026-12-04 17:45:32) on an
ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB DDR3-1333 ECC RAM)
selected RTL8111F (`10ec:8168` revision 07 at `02:00.0`), RTL8127
(`10ec:8127` revision 05 at `03:00.0`), RTL8139 (`10ec:8139` revision 10 at
`05:06.0`) and SK-9521 (`1148:4320` revision 18 at `05:07.0`). All four
reported `link=1` at 3.3 s, and pass 0 completed with zero errors at
`ts=1071.0 ev=pass_end pass=0 errors=0 status=pass` before pass 1 started.
However, on the RTL8139 target the MTLOG stream omitted the longest
`ev=net diag=` records and the unsupported `1969:1063` record, and other lines
appeared out of order. The same corruption reproduced in a second run (RTC
2026-12-04 18:40:21), so this is recorded as a partial success despite the
clean pass.
The fixed RTL8139 TX completion was validated with build `0def8a1` (RTC
2026-12-04 22:04:12) on the same ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640,
8126 MiB DDR3-1333 ECC RAM), selecting RTL8111F (`10ec:8168` revision 07 at
`02:00.0`), RTL8127 (`10ec:8127` revision 05 at `03:00.0`), RTL8139
(`10ec:8139` revision 10 at `05:06.0`) and SK-9521 (`1148:4320` revision 18
at `05:07.0`). RTL8127, RTL8139 and SK-9521 linked at 3.3 s; RTL8111F
reported `link=0` initially and logged `netlinkup` at `link_ms=3795`. All four
targets produced identical MTLOG output, with no missing or reordered records.
Pass 0 completed with zero errors at
`ts=1070.6 ev=pass_end pass=0 errors=0 status=pass`, and pass 1 started.
The fixed RTL8139 TX completion was further validated with build `0def8a1`
(version string `9.10.c129cbe`, RTC 2026-12-05 11:02:09) on the same ASUSTeK
M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB DDR3-1333 ECC RAM), this time
selecting Intel 82574L (`8086:10d3` revision 00 at `02:00.0`), RTL8139
(`10ec:8139` revision 10 at `04:06.0`) and SK-9521 (`1148:4320` revision 18
at `04:07.0`); the unsupported `1969:1063` controller at `03:00.0` was also
enumerated. All three selected targets reported `link=1` at 3.3 s. The MTLOG
stream contained the full set of `ev=net diag=` records and the unsupported
`1969:1063` record in order, with no missing or reordered lines. Pass 0
completed with zero errors at
`ts=1071.0 ev=pass_end pass=0 errors=0 status=pass`; pass 1 started, and the
run later reached pass 3 at 85% (test 9 at 23%) at `ts=9556.0` with
`errors=0`.
Another run with build `0def8a1` (version string `9.10.c129cbe`, RTC
2026-12-05 23:49:16) on the same ASUSTeK M4A78LT-M-LE is recorded as a partial
failure. The RTL8111C (`10ec:8168` revision 02 at `02:00.0`) was detected by
the Realtek driver but reported unavailable: `selected=0 state=3 link=0`,
where `state=3` is `NET_FAILED`; it emitted no `ev=net diag=` record. This NIC
had worked in earlier runs on this board. Intel 82574L (`8086:10d3` revision 00
at `03:00.0`), DGE-528T (`1186:4300` revision 10 at `05:06.0`, Realtek 8169SC
class) and SK-9521 (`1148:4320` revision 18 at `05:07.0`) were selected and
reported `link=1` at 3.3 s, and the unsupported `1969:1063` controller at
`04:00.0` was enumerated. The MTLOG stream itself remained ordered with no
missing records. The provided excerpt ends during pass 0 test 5 at 21% with
`errors=0`, so the run is recorded only as a partial failure of the RTL8111C.

The failure was later diagnosed with temporary instrumentation. It was not
specific to the simultaneous 82574L target or to warm boot: it reproduced
with different target sets and boot types, while the PCI command register,
BARs and MMIO window remained valid. The Realtek PHYAR register at offset
0x60 intermittently failed to complete a transaction: a write left bit 31
set (`0x80001200`), or a read never saw bit 31 set (raw `0x00000000`), and
the register was unchanged when sampled 10 ms and 110 ms later, so the
engine was wedged rather than slow. Every failure occurred in
`realtek_mii_restart()`, on the command issued immediately after a
completed BMCR access. The RTL816x PHYAR register requires a 20 us delay
after a read or write completes and before the next command is issued;
Linux `r8169` applies this on both paths, but the memtest86+ helpers
returned immediately. Build `26e47ea` (version string `9.10.26e47ea`) adds
that delay after each completed PHYAR read or write. With it, the RTL8111C
initialized successfully in five consecutive four-target warm boots, two
two-target warm boots and a four-target cold boot (PSU drained), reporting
`state=2` with no PHYAR timeout. Build `3a29f8a` (version string
`9.10.3a29f8a`), with the temporary diagnostics removed, then completed a
four-target cold boot with a full first pass and two warm bring-ups, plus
control runs with RTL8111F, RTL8127, BCM5751, RTL8139 and SK-9521. The
delay is retained.

Build `7c9651b` (`9.30.7c9651b`, RTC 2026-12-24 20:05:37) completed a
single-pass run with zero errors on an HP ProLiant DL560 Gen9 (Intel Xeon
E5-4669 v4, 262016 MiB RAM, DDR4-2397) with BCM5719 (`14e4:1657` revision 01
at `03:00.0`, tg3), Intel 82571EB/82571GB (`8086:105e` revision 06 at
`07:00.0`, intel), Intel 82599 (`8086:10fb` revision 01 at `0a:00.0`, intelx)
and Intel X540-AT2 (`8086:1528` revision 01 at `44:00.0`, intelx) selected
simultaneously. All four linked at 4.0 s, held `lost=0`, and ended with
`ts=1873.1 ev=pass_end pass=0 errors=0 status=pass` followed by
`ts=1873.1 ev=done passes=1 status=pass`. This completes the physical retest
of the X540-AT2 2 MiB aperture after the MMIO mapping fix. RTL8111F, RTL8126,
AQC107S and AQC113 were present but not selected.

Build `7c9651b` (`9.30.7c9651b`, RTC 2026-12-24 21:06:34) completed a
second single-pass run with zero errors on the same DL560 Gen9 with RTL8111F
(`10ec:8168` revision 07 at `04:00.0`, realtek), RTL8126 (`10ec:8126`
revision 01 at `41:00.0`, realtek), AQC107S (`1d6a:87b1` revision 02 at
`47:00.0`, marvell) and AQC113 (`1d6a:04c0` revision 03 at `4a:00.0`,
marvell) selected simultaneously. RTL8111F, RTL8126 and AQC107S linked at
4.0 s; AQC113 logged `netlinkup` at `link_ms=7116`. AQC113 reported the usual
early loss (`lost=9` from `ts=30.0` onward), with no test errors, and the run
ended with `ts=1873.0 ev=pass_end pass=0 errors=0 status=pass` followed by
`ts=1873.0 ev=done passes=1 status=pass`.

The following is intentionally not imported: `bnx2` (requires the proprietary
`bnx2_fw.h` firmware blob).

Build `5fb69441` (`9.30.5fb6944`, RTC 2026-12-26 23:46:15) completed a full
native first pass with zero errors on an HP ProLiant DL380 Gen9 (Intel Xeon
E5-2667 v4, 130944 MiB RAM, DDR4-2397 CAS 17-17-17-39) using the BCM57416
TX-only `NET_RX=0` path. It selected BCM5719 (`14e4:1657` revision 01 at
`02:00.0`, tg3) and BCM57416 (`14e4:16d8` revision 01 at `04:00.0`, bnxt).
Both reported `selected=1 state=2 link=1` at 3.0 s and `nbr=1 arp=0 arpmiss=0`
with `txerr=0`, `rxdrop=0`, `rxother=0`, `linkdrop=0` and `lost=0` throughout
pass 0. The BCM57416 diagnostic snapshot reported `chip_num=16d8`, and pass 0
ended with zero errors at
`ts=2662.1 ev=pass_end pass=0 errors=0 status=pass`. The supplied log continues
through pass 1 test 3 at `ts=3064.5` without `ev=done`.
