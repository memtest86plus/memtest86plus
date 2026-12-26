# UDP logging and console output

Networking is optional and currently supported on i586, x86_64, AArch64 and
LoongArch64. Ordinary builds use `NETWORK=0`, omit network objects and retain
the serial console. Enable only the driver families you need:

```sh
make -C build/x86_64 NETWORK=1 NET_RX=1 NET_DRIVERS="intel realtek skge sky2 tg3 bnxt intelx marvell"
make -C build/i586 NETWORK=1 NET_RX=1 NET_DRIVERS=intel
make -C build/aarch64 NETWORK=1 NET_RX=1 NET_DRIVERS="intel realtek"
make -C build/loongarch64 NETWORK=1 NET_RX=1 NET_DRIVERS=realtek
make -C build/x86_64 NETWORK=1 NET_RX=1 NET_DRIVERS="intel tg3" NET_DRIVERS_DIAGS="intel tg3"
make -C build/x86_64 NETWORK=1 NET_DRIVERS=intel
```

`NET_RX` is 0 by default: ARP and Ethernet receive are compiled out, and
`netdev_rx()` only frees incoming buffers. Every target must then carry an
explicit next-hop MAC using the `@MAC` grammar below. `NET_RX=1` enables the
stack receive path; when receive is off, the intel, intelx, realtek, marvell,
skge, sky2 and tg3 drivers also skip RX ring/buffer allocation and leave the
receiver and RX DMA disabled. With receive enabled, each interface drains its
RX ring at most once per millisecond; TX and link polling keep the normal
service cadence. Intel, IntelX, Realtek and Marvell adapters accept only their
configured MAC and broadcast frames, so foreign unicast/multicast traffic stays
out of the DMA rings and the stack. A target with a static next-hop MAC uses the
same receive-less path at runtime: even in an `NET_RX=1` build, its RX rings
and buffers are not allocated, its receiver stays disabled and its incoming
frames are discarded, while the remaining targets keep receiving. In a
`NET_RX=1` build, bnxt cannot skip its firmware-driven RX bring-up; frames
delivered to a static-target bnxt are discarded instead. In `NET_RX=0`
builds, bnxt is limited to BCM57416 (`14e4:16d8`), which uses a TX-only HWRM
sequence without RX ring, VNIC, L2-filter or RX-buffer setup. Other bnxt
models remain `NET_RX=1` only and are not matched in an RX-less build. Use
`NET_RX=1` when ARP is required or for other bnxt controllers. Hosted tests
cover the RX-less match restriction and arena sizing. Build `5fb69441` completed
a full native first pass with zero errors using the BCM57416 TX-only path on an
HP ProLiant DL380 Gen9; the supplied log excerpt continues into pass 1.

In a seven-driver x86_64 build (intel, intelx, realtek, marvell, skge, sky2,
tg3), enabling RX raises `.text` from 238,112 to 245,173 bytes. The hosted
per-interface model grows by 17,152 bytes for intel/intelx, 17,088 for skge,
17,920 for marvell, 19,552 for sky2, 27,190 for realtek (including its 8 KiB
legacy RX buffer) and 49,664 for tg3 (the two 512-entry RX descriptor rings);
these figures include the eight additional compatibility packet buffers present
only in RX-enabled builds. The page-rounded console arena, on the same basis
as the table below (including the per-interface DMA-alignment page), grows from
72 to 100 KiB for realtek, 80 to 96 KiB for skge, 88 to 108 KiB for sky2, 96 to
148 KiB for tg3, 84 to 104 KiB for intel/intelx and 80 to 96 KiB for marvell.
Bypassing the receive path for a static neighbour adds 766 bytes to the
RX-enabled `.text`; rate-limiting ARP replies adds another 131 bytes; RX polling
pacing and destination filtering add 182 more and remove 20 bytes from the
RX-less image, where the dormant RX poll blocks fold away. Compact PCI device
selectors add 317 bytes to the RX-enabled image and 354 bytes to the RX-less
image.

An empty `NET_DRIVERS` builds the protocol core without hardware drivers.
`NET_DRIVERS_DIAGS` is empty by default and must be a subset of `NET_DRIVERS`;
listing a driver there enables its diagnostic snapshot. When the list is empty,
the per-interface diagnostic storage and `diag` records are omitted entirely.
Architecture-local generated headers are updated by content comparison.
Changing any of these settings rebuilds affected objects, including when
timestamps have coarse resolution. Switching back to `NETWORK=0` excludes stale
network objects from the image. On LoongArch64 the realtek driver family is
enabled for validation with the RTL8111/8168. On AArch64 the intel and realtek
families are enabled for QEMU validation with the emulated e1000 and RTL8139;
the other driver families, physical AArch64 hardware and non-coherent DMA
platforms have not been validated there.

## Select an interface

Boot once with `netconsole=list` or `nc=list` to display all Ethernet
controller PCI BDFs, PCI IDs and revisions. Listing reads configuration space
without starting controllers. `driver=none` marks controllers unsupported by
the compiled drivers; they can be listed but not selected. Then configure a
target:

```text
netconsole=log,6665@192.168.1.20/pci:0000:03:00.0,6666@192.168.1.10
netconsole=console,6665@192.168.1.20/pci:0000:03:00.0,6666@192.168.1.10
netconsole=log,6665@192.168.1.20/pci:d1f0,6666@192.168.1.10
nc=l,6665@192.168.1.20/pci:0:3:0.0,6666@192.168.1.10
nc=c,6665@192.168.1.20/pci:0:3:0.0,6666@192.168.1.10
nc=l,6665@C0A80114/pci:0:3:0.0,6666@C0A8010A@020000000001
nc=l,6665@C0A80114/pci:0:3:0.0,6666@C0A8020A,C0A80101@020000000002
```

The complete grammar is:

```text
netconsole|nc=log|console|l|c,source-port@source-ip/pci:(d<device>f<function>|DOMAIN:BUS:DEVICE.FUNCTION),destination-port@destination-ip[@peer-mac][,gateway-ip[@gateway-mac]]
```

`nc=` is an alias for `netconsole=`; `l` and `c` abbreviate `log` and
`console`. Domain, bus and device accept 1-4, 1-2 and 1-2 hexadecimal digits
respectively; function accepts exactly one. Leading zeroes may be omitted, so
`pci:0:3:0.0` is equivalent to `pci:0000:03:00.0`. The domain must still be
zero, and all field ranges are unchanged.

Every IPv4 address may instead be written as exactly eight hexadecimal digits
giving the 32-bit address directly, so `C0A80114` and `192.168.1.20` are
equivalent. Hexadecimal is case-insensitive and the same unicast checks apply.
A MAC address is six octets of exactly two hexadecimal digits. A colon may
optionally follow any complete octet, so `02:00:00:00:00:01`,
`020000000001`, `02:0000000001` and `0200:00000001` are equivalent. A colon
anywhere else is rejected.

`pci:d<device>f<function>` selects a controller by enumeration order. Device
numbers start at 1 and count distinct bus:device groups among the discovered
Ethernet controllers in ascending BDF order; function numbers start at 0 and
count the functions present in that group. All discovered Ethernet controllers
count, including ones with no compiled driver, so the numbering matches the
listing and `lspci`. Selecting a missing or unsupported function leaves the
target unavailable. For example, `pci:d1f0` is the first function of the first
Ethernet device, and `pci:d3f1` is the second function of the third device.

Both ports and both static IPv4 addresses are mandatory. BDF fields and the
eight-digit IPv4 form use hexadecimal; ports use decimal. Up to
four repeated options select separate logical interfaces, each with its own
mode. Duplicate selections are rejected. A few dual-MAC controllers expose
two logical ports behind one BDF, but such cards are scarce and are not
supported: each selected controller provides one logical interface.
Different PCI functions can be selected independently. MTLOG `ev=net` records
mark `selected=1` when a configured target on that controller is running, in
either log or console mode; listing alone does not select a controller.
`state` reports the target lifecycle state and `link` reports its last known
carrier state. A target rejected before or during start carries `skip=N`
(`1` budget, `2` arena, `3` prepare, `4` start, `5` guard) so a silently
absent interface is visible. A target rejected at prepare adds a
comma-separated sub-reason, `skip=3,N` (`1` selector unresolved, `2` command
register not quiescent, `3` capability chain, `4` required capability bits
could not be cleared, `5` BAR sizing, `6` bridge window, `7` image overlap,
`8` memory map, `9` IOMMU), and the status row appends the same number to the
reason word. A start failure adds `start=N` (`1` driver start failed, `2`
compatibility pool exhausted, `3` invalid MAC). When a start failure came from
the MMIO mapping,
the same line adds `mmio=N` (`1` range, `2` PAT, `3` arena, `4` overlap,
`5` aperture, `6` split, `7` map); an omitted field means no mapping failure
was recorded. The `ev=net` record carries the same `mmio=N` field when the
start failed while mapping the BARs.

Controllers selected in `NET_DRIVERS_DIAGS` emit an additional `ev=net` record
after the inventory line. It repeats `pci`, `id` and `driver`, then carries
`diag` as 16 comma-separated, zero-padded 32-bit hexadecimal words. The record
is omitted when every word is zero. When any of words 16-31 is nonzero, a
second record carries them as `diag2=`. For `intel`, the words cover driver flags,
control/status/filter registers, RX/TX ring head/tail positions, DMA addresses,
producer/consumer indexes and ring control. For `intelx`, the words cover
control, link, receive, transmit and filter registers, ring head/tail
positions, ring DMA addresses, producer/consumer indexes, and driver flags.
For `skge`, they cover chip/PHY identity, RAM and interrupt configuration,
control/GPIO/MAC registers, link settings, ring DMA and TX/RX ring indexes.
For `sky2`, they cover chip flags, TX/RX indexes, receive data size, LE and
status-ring DMA, link/flow state, first TX/RX ring DMA, and control/GPIO
registers. For `tg3`, they cover PCI/PHY identity, link configuration and
active state, MAC/MI/RX/TX/GRC/DMA control, TX/RX indexes, and the TX DMA
mapping. For `bnxt`, they cover cached chip and port identity, HWRM status,
link state, ring indexes and counts, and the transmit DMA address. The `bnxt`
snapshot does not issue HWRM commands. For Realtek RTL8125/RTL8126/RTL8127,
the words cover MAC version, configuration method and flags, PCI
device/revision, TxConfig/RxConfig, PHY status, TPPoll, ring DMA addresses and
indexes, MAC address, RMS/CPCR and MISC. For Marvell AQC107/AQC113, the words
cover backend and PCI revision, link and firmware status, chip identity, ring
DMA addresses and indexes, DMA receive/transmit counters, RX drop and MAC error
counters, cached link state and mailbox address. All snapshots are read-only
and do not reset devices, issue firmware commands or read write-one-to-clear
interrupt status.

Link transitions are reported as separate MTLOG records:

```text
MTLOG ts=7.4 ev=netlinkup pci=0000:01:00.0 id=8086:1528 driver=intelx link_ms=7450
MTLOG ts=95.2 ev=netlinkdown pci=0000:02:00.0 id=8086:1563 driver=intelx link_ms=95230
```

`link_ms` is the millisecond offset from the start log record. The `ts=` prefix
keeps the usual decisecond precision. Link-up and link-down transitions are
captured when the networking core next polls the interface, not when the log
line is finally transmitted. Repeated flaps between polls are coalesced; at
most one pending up and one pending down event are retained per interface. The
first link-up already visible in the inventory is not repeated. Early link-up
events are suppressed until the first test starts; link-down events are also
suppressed before then, but remain reported for the rest of the run, including
between tests. Link events are skipped when no millisecond clock is available.

Without a gateway, ARP resolves the destination directly. To send through a
router, append its IPv4 address:

```text
netconsole=log,6665@192.168.1.20/pci:0000:03:00.0,6666@192.168.2.10,192.168.1.1
```

A static next-hop MAC can be attached to the IP it belongs to. For an on-link
destination the peer MAC follows the destination address; for a routed
destination the gateway MAC follows the gateway address:

```text
nc=log,6665@192.168.1.20/pci:d1f0,6666@192.168.1.10@02:00:00:00:00:01
nc=log,6665@192.168.1.20/pci:d1f0,6666@192.168.2.10,192.168.1.1@02:00:00:00:00:02
```

The MAC form is only valid without a gateway for the peer address, and only
with a gateway for the gateway address. Supplying one prefills the neighbour
cache and skips ARP for that target; the link state can still flap without
discarding the configured MAC. In an `NET_RX=1` build, such a target also
bypasses the receive path at runtime: no RX ring or buffers are allocated, the
receiver remains disabled and incoming frames are dropped, so it never answers
ARP requests. The other targets, and targets without an explicit MAC, keep
receiving and resolving by ARP. Their replies are spaced at least 100 ms
apart per interface and are suppressed while the transmit path is backing
off, so a peer cannot use the host as an ARP reflector. Suppressed replies are
counted as `arpdrop` in the per-test netdiag record. The compact `@MAC`
form saves characters for the Linux boot protocol's 255-character
command-line limit. Together with the eight-digit IPv4 form, four targets fit
comfortably; this example is 231 characters without the `mt86plus` prefix:

```text
nc=l,6665@C0A80114/pci:0:2:0.0,6666@C0A8010A@020000000001 nc=l,6665@C0A80115/pci:0:3:0.0,6666@C0A8010A@020000000001 nc=l,6665@C0A80116/pci:0:5:6.0,6666@C0A8010A@020000000001 nc=l,6665@C0A80117/pci:0:5:7.0,6666@C0A8010A@020000000001
```

The receiver never sends commands to Memtest86+. There is no DHCP, DNS, VLAN,
IPv6, incoming UDP application traffic or fragmentation. Ethernet carries
unicast IPv4/UDP with TTL 64, DF, and verified checksums; ARP uses broadcast.
Payloads are at most 256 bytes; MTLOG records are capped at 255 bytes and
larger console spans are split. The NIC generates FCS.

## Receive output

On the destination machine, this Python receiver prints each datagram:

```sh
python3 -u -c 'import socket,sys; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(("",6666)); exec("while True:\n sys.stdout.buffer.write(s.recv(65535)); sys.stdout.buffer.flush()")'
```

Use an ordinary terminal, or run the receiver inside `tmux`/`screen`, for
console mode. Datagrams contain complete ANSI escape sequences and their own
position/style. A full redraw every ten seconds repairs packet loss or
reordering. No keyboard input is accepted through the network.

Log mode emits the same complete MTLOG records as serial `log=ttyS0,115200`.
Both sinks may be enabled together. The first line reports the build features:
`MTLOG ts=0.0 ev=start version=... arch=... features="..."`. The quoted
features list uses `-NETWORK` alone when networking is disabled; otherwise it
contains `+NETWORK +NET_RX=0/1 +NET_DRIVERS=... +NET_DRIVERS_DIAGS=...`,
with comma-separated driver names and explicit empty values for either list.
A compile-time assertion keeps this record within the `slog_buf` payload
limit. Each network log target has thirty-six queued records. Overflow drops
new records and emits a cumulative
`MTLOG ts=... ev=net_loss records=N` once transmission becomes possible. At test
and pass event boundaries, one bounded service pass runs before the next
snapshot is queued, reducing burst pressure without changing the queue capacity.
UDP does not acknowledge delivery; an unavailable receiver cannot block RAM
testing.
`maxpasses=N` applies when a serial or network log sink is configured: a
final `ev=done` record and bounded drain precede reboot.

## Memory ownership and limitations

Only selected controllers allocate storage. PCI resources are validated and
quiesced before BAR sizing. Complete decoded MMIO apertures are excluded
from RAM testing while neighbouring RAM remains testable. Heap descriptors
are refreshed before the first pinned SMP/USB allocation. Physical capacity
reporting remains independent of testable/reserved pages.

The shared receive path accepts frames up to 512 bytes (`NET_RX_FRAME_MAX`);
transmit packets use a 512-byte `net_packet_t`. Drivers whose hardware DMA
unit is 1 KiB keep that buffer and rely on the shared path to drop larger
frames. The largest generated UDP frame is 298 bytes, and nothing the stack
consumes approaches the 512-byte limit.

Interface state, queues, descriptor rings and packet buffers occupy pinned
arenas below 4 GiB. CPU mappings and physical DMA addresses are distinct.
No persistent callback or movable-image pointer is stored in those arenas.
MMIO uses an existing strong UC PAT entry, minimal split page tables, and
reconnects to the relocated paging roots. Polling is bounded and belongs to
the current memory-test master. A coordinated suspend precedes copying the
image; DMA can complete while the service is suspended. Resume occurs after
the relocation rendezvous.

ACPI DMAR/IVRS tables are parsed and each remapping unit is inspected. If a
unit reports translation enabled (Intel VT-d `GCMD.TE` or AMD-Vi `IOMMUEn`),
the enable bit is cleared for the duration of memtest and the status bit is
polled with a bounded timeout; if the unit cannot be disabled, the target is
unavailable. This deliberately bypasses DMA protection while memtest owns the
machine. There is no IOVA mapping implementation. Malformed tables, resources,
missing UC mapping support, allocation failure, reset/PHY failure and
unsupported hardware leave the target unavailable.
Shutdown disables interrupts, stops DMA and clears PCI bus mastering. Failed
stops quarantine the arena; reservations are never returned to RAM testing.
MSI and MSI-X are never enabled. Capability setup clears their enable bit
(and masks every MSI-X vector) and verifies the read-back; release restores
the other capability bits but leaves the enable bit clear, so a stale vector
cannot write into memory that memtest now owns.

The imported drivers are pinned to iPXE
`8a310fe62dba99269ce4e73e4f4b2f2ae9f8e83b` and use the layout described in
[driver provenance](../system/net/PROVENANCE.md). This branch contains only
that re-imported layout; the old flat drivers remain on comparison
branches. The tg3 BCM5701 A0 firmware
workaround is excluded and that revision is rejected. Unknown tg3 ASIC
revisions are rejected. Adapter-resident boot firmware handshakes are retained;
no firmware blobs are included. The imported sky2 receive path reports
length/FIFO/PHY errors through `netdev_rx_err()` in `sky2_receive()` and then
counts the returned `NULL` again as `-ENOMEM` in `sky2_status_intr()`, so
`rx_drops` overcounts those errors. That upstream behaviour is retained because
RX defaults off.

## Footprint and validation

Run the reproducible commands in [tests/net/README.md](../tests/net/README.md).
`footprint.py` reports file/image bytes, allocated sections, BSS, runtime
relocation entries/bytes and the storage in slots those relocations update.
It checks dynamic-table addresses so discarded relocation sections cannot
produce a misleading successful report. `--baseline` reports the difference
from a disabled build. `--reservations` compiles a hosted size probe; its RAM
model is separate from image/BSS bytes and labels the host pointer width.

All-driver builds carry runtime relocation entries and relocated pointer slots;
`footprint.py` reports the exact counts for the build under test. `net_info()`
snapshots at most `NET_INFO_MAX` (16) controllers, bounding the stack buffer
used by the status and report paths; discovery still sees every controller up
to `NET_MAX_CONTROLLERS` (32), and entries beyond the snapshot limit are
omitted from a snapshot.

The following 64-bit arena budgets describe RX-enabled (`NET_RX=1`) builds
and include interface state, alignment allowance and, for log mode,
thirty-six records:

| Driver | Console arena | Log arena | Budget |
|---|---:|---:|---:|
| Intel | 104 KiB | 112 KiB | 120 KiB |
| Realtek | 100 KiB | 108 KiB | 116 KiB |
| skge | 96 KiB | 104 KiB | 112 KiB |
| sky2 | 108 KiB | 116 KiB | 124 KiB |
| tg3 | 148 KiB | 156 KiB | 164 KiB |
| bnxt | 108 KiB | 120 KiB | 128 KiB |
| Intel 10G | 104 KiB | 112 KiB | 120 KiB |
| Marvell AQtion | 96 KiB | 104 KiB | 112 KiB |

Add one shared runtime page, one DMA-alignment page per interface, MMIO
metadata pages and one 4 KiB table per boundary/register 2 MiB block
needing a split. Reservations occur on demand;
failed reservations remain excluded. tg3 retains 512-entry hardware rings
with eight packet buffers. sky2 and skge are limited to port 0 and one logical
interface per BDF; bnxt uses one CQ/NQ/TX/RX queue and claims physical
functions only (SR-IOV Virtual Functions are rejected). Marvell AQtion keeps one
64-entry TX/RX ring pair but posts 16 receive buffers to preserve transmit
buffers in the shared compatibility pool. Compiler, target ABI and selected
hardware affect measurements.

The local validation passes hosted assertions and ASan/UBSan, all enabled
driver profiles on both x86 architectures, configuration switches without
cleaning, and four disabled builds. QEMU e1000 and rtl8139 log and console
captures pass on i586/x86_64, including service at 1 MiB and 4 MiB, serial/UDP
MTLOG equality, maxpasses reboot and periodic full screen redraw. Two x86_64
e1000 targets also pass with an explicit gateway. CI defines native GCC builds
and GCC/Clang hosted jobs; those CI jobs have not been run locally.

AArch64 QEMU `virt` validation (AAVMF firmware, 1024 MiB RAM, `cortex-a72`)
passes with emulated e1000 (`8086:100e` revision 03, intel) and RTL8139
(`10ec:8139` revision 20, realtek) adapters. Both `NET_RX=1` runs reported
`selected=1 state=2 link=1`, resolved ARP, emitted MTLOG over UDP with
`txerr=0`, and completed a one-pass run with zero memory errors and
`ev=done passes=1 status=pass`. This is emulated validation only; physical
AArch64 hardware, non-coherent DMA platforms and the other driver families
have not been validated there.

Hosted mocks and emulated output validate software paths; they cannot establish
physical hardware coverage. A physical test report must
identify PCI vendor/device ID, revision, adapter/board model, firmware boot
mode and toolchain, and retain packet captures across relocation, link loss,
master changes and reboot. QEMU covers Intel e1000/e1000e/igb and Realtek
rtl8139. Build `9870ad4`
completed a full first pass with zero errors for Realtek RTL8126
(`10ec:8126` revision 01, `41:00.0`) in an HP ProLiant DL560 Gen9 (Intel
Xeon E5-4669 v4, 262016 MiB RAM)
(`ts=1873.2 ev=pass_end pass=0 errors=0 status=pass`); the link was up and
the RTL8126 diagnostic record was emitted. The first physical RTL8127 test,
using build `48b5517` on an ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640,
8126 MiB RAM), selected `10ec:8127` revision 05 at `02:00.0` and emitted
its diagnostic snapshot, but reported `link=0` and no `netlinkup` through
154.9 s; the RTL8127-side link LEDs were not observed to light. The switch
port's speed LED indicated a 1 Gbps link. MTLOG was received through the
BCM5722 (`14e4:165a` revision 00, `03:00.0`, tg3), which linked at 4.0 s;
a skge target linked at 106.2 s. Build `382023b`, which adds GPHY OCP page
tracking, completed a full first pass with zero errors for the same
`10ec:8127` revision 05 at `02:00.0`
(`ts=1070.8 ev=pass_end pass=0 errors=0 status=pass`); its initial record
reported `link=1`, and MTLOG was received through the RTL8127, BCM5722 and
skge (`1148:4320` revision 18, `05:07.0`) targets with matching streams.
After an Esc warm reboot, RTL8127 re-established link and pass 0 also
completed with zero errors
(`ts=1071.6 ev=pass_end pass=0 errors=0 status=pass`); all three NICs produced
identical output, and pass 1 then started. A simultaneous AQC107
(`1d6a:87b1` revision 02, `47:00.0`) and AQC113 (`1d6a:04c0` revision 03,
`4a:00.0`) run using build `9870ad4` on the same DL560 Gen9 selected both
interfaces and emitted diagnostics. Both handled their initial link-up after
cable insertion at 25.4 s and 30.0 s, but then stopped transmitting packets
within 30 s of link-up; packet capture showed no further ARP output. That run
did not complete a pass. A later three-target run with build `382023b` on the
same DL560 Gen9 selected AQC107, AQC113 and tg3 (`14e4:1657` revision 01,
`03:00.0`). AQC107 and tg3 reported `link=1` at 4.0 s; AQC113 initially
reported `link=0`, then logged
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
was present but not selected. Intel and RTL8126 reported `link=1` at 4.0 s;
AQC107 logged
`ts=4.5 ev=netlinkup pci=0000:47:00.0 id=1d6a:87b1 driver=marvell port=0
link_ms=4519` and AQC113 logged
`ts=7.0 ev=netlinkup pci=0000:4a:00.0 id=1d6a:04c0 driver=marvell port=0
link_ms=7052`. MTLOG remained continuous and consistent across all four
targets, and `ts=1873.8 ev=pass_end pass=0 errors=0 status=pass` was followed
by pass 1.
No further AQC TX completion or link changes are needed for this failure.
A later four-target run with build `25d74d7` (`9.10.25d74d7`, RTC
2026-12-02 20:45:21) repeated the simultaneous Intel 82571EB/82571GB
(`8086:105e` revision 06, `07:00.0`), RTL8126 (`10ec:8126` revision 01,
`41:00.0`), AQC107 (`1d6a:87b1` revision 02, `47:00.0`) and AQC113
(`1d6a:04c0` revision 03, `4a:00.0`) selection on the same DL560 Gen9; tg3
was present but not selected. Intel, RTL8126 and AQC107 reported `link=1` at
4.1 s; AQC113 logged
`ts=7.0 ev=netlinkup pci=0000:4a:00.0 id=1d6a:04c0 driver=marvell port=0
link_ms=7090`. MTLOG remained continuous,
`ts=1873.5 ev=pass_end pass=0 errors=0 status=pass` was followed by pass 1,
and the run was manually stopped at `ts=3263.0` after reaching 23% of pass 1
and 64% of test 6 because it had outlived its usefulness.
A full first pass completed with
zero errors for RTL8168 (`10ec:8168` revision 06) in an
ASUSTeK N53SV (Intel Core i7-2670QM, 16 GiB RAM) using build `fdfabd8`.
A later full first pass on the same N53SV using a `d78d6fb`-based build with
the RX descriptor validation fix also completed with zero errors
(`ts=1448.7 ev=pass_end pass=0 errors=0 status=pass`).
A simultaneous two-target run using build `f8dae8b` validated Intel
82571EB/82571GB (`8086:105e` revision 06) and Broadcom BCM5719
(`14e4:1657` revision 01) in an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4,
262016 MiB RAM); both MTLOG streams matched for over six minutes. Build
`e70fd35` later completed a full first pass with zero errors on the same
DL560 Gen9 (`ts=1873.4 ev=pass_end pass=0 errors=0 status=pass`).
A simultaneous two-target run using build `9f622f8` validated Realtek
RTL8111-family RTL8168 (`10ec:8168` revision 02) at `02:00.0` and Broadcom
BCM5722 (`14e4:165a` revision 00) at `03:00.0` in an ASUSTeK M4A78LT-M-LE
(AMD Athlon II X4 640, 8126 MiB RAM). Pass 0 completed with zero errors, and
both receivers printed matching content. The initial `ev=net` record reported
`link=0` for the BCM5722; the link came up shortly afterwards.
Build `96cb923` also ran an RTL8111F (`10ec:8168` revision 07, `02:00.0`) and
BCM5722 (`14e4:165a` revision 00, `03:00.0`) simultaneously on the same
M4A78LT-M-LE under BIOS boot. Tests 0-7 completed with zero errors and test 8
reached 69% of pass 0 before the run was stopped; a complete pass remains
pending. The BCM5722 linked at 4.1 s. Intentional cable pulls produced link
down/up events on the RTL8111F at 288.4/303.0 s and 339.1/361.8 s, and on the
BCM5722 at 390.1/412.8 s and 431.2/455.2 s; both links recovered and testing
continued.
A later simultaneous i350-T4 (`8086:1521` revision 01, `02:00.0`) and
82574L (`8086:10d3` revision 00, `03:00.0`) run using build `e70fd35` on the
same M4A78LT-M-LE completed a full first pass with zero errors
(`ts=1070.6 ev=pass_end pass=0 errors=0 status=pass`) without the previous
general-protection fault, validating the relocation-safe Intel descriptor
dispatch.
A build `dba8310` run on an ASUS KGPX-Q32-QDR-1U (four Opteron 6272 sockets,
130988 MiB RAM) with firmware IOMMU enabled parsed IVRS and brought up the
Intel 82580 (`8086:150e` revision 01, `02:00.0`) interface with `link=1`;
a full pass remains pending.
A simultaneous SysKonnect SK-9521 (`1148:4320` revision 18, `03:06.0`) and
DGE-528T (`1186:4300` revision 10, `03:07.0`) run using build `e70fd35` on the
same M4A78LT-M-LE completed a full first pass with zero errors
(`ts=1070.4 ev=pass_end pass=0 errors=0 status=pass`), validating skge and
Realtek together. A simultaneous Netgear GA311 rev A1 (RTL8169S,
`10ec:8169` revision 10, `03:07.0`) and DGE-530T (88E8001, `1186:4b01`
revision 11, `03:06.0`) run using build `e70fd35` on the same board also
completed a full first pass with zero errors
(`ts=1071.1 ev=pass_end pass=0 errors=0 status=pass`). A simultaneous generic
RTL8139D (`10ec:8139` revision 10, `03:06.0`) and NW-100 (RTL8169SC,
`10ec:8169` revision 10, `03:07.0`) run using build `e70fd35` on the same
board also completed a full first pass with zero errors
(`ts=1070.1 ev=pass_end pass=0 errors=0 status=pass`). A simultaneous i350-T4
(`8086:1521` revision 01, `02:00.0`) and BCM5751 (`14e4:1677` revision 21,
`03:00.0`) run using build `e70fd35` on the same board completed a full first
pass with zero errors (`ts=1071.3 ev=pass_end pass=0 errors=0 status=pass`);
the BCM5751 initially reported `link=0` and linked shortly afterwards.
A single-target run using build `d3b1f0c` validated Intel 82579LM
(`8086:1502` revision 04) in an HP 1588h (Intel Core i5-2400, 3984 MiB RAM);
the first pass completed with zero errors
(`ts=499.1 ev=pass_end pass=0 errors=0 status=pass`).
Preliminary physical coverage also exists for a Broadcom BCM5764M
(`14e4:1684` revision 10) in an HP 0B4Ch: interface selection and MTLOG
startup were verified; a full pass remains pending.
Physical coverage exists for sky2 on a Marvell 88E8055 (`11ab:4363` revision
13) in a Samsung R510/P510. The first run exposed startup queue loss caused by
ARP retries before link-up; link-aware ARP and timestamped loss reporting are
now implemented. A control run at `fdfabd8` remained operational for over one
minute. A later cable-disconnected start lost two records as expected and
reported a timestamped `net_loss`. Build `575fce6` (RTC 2026-12-04 11:53:03)
on the same Samsung R510/P510 (Intel Core2 Duo T6400, 4091 MiB RAM, DDR2-800)
then selected `11ab:4363` revision 13 at `06:00.0`, reported `link=1` at 3.3 s,
and emitted its diagnostic snapshot
`b4033101,0000008c,00010000,00140000,00000400,bf88c000,bf88d000,bf88a000,00000000,ffffff01,00000300,000000ff,00000000,bf88e010,a603964a,00ff2820`;
MTLOG remained continuous and
`ts=1807.4 ev=pass_end pass=0 errors=0 status=pass` was followed by pass 1.

Build `a65bf66` (version string `9.10.a65bf66`, code commit `a5d3984`,
RTC 2026-12-06 22:25:13) repeated the full first pass on the same Samsung
R510/P510 through `11ab:4363` revision 13 at `06:00.0`; MTLOG remained
continuous and `ts=1807.2 ev=pass_end pass=0 errors=0 status=pass` was
followed by pass 1.

Build `f968f42` (`9.10.f968f42`, RTC 2026-12-07 17:05:55) completed two
full passes on a PowerEdge R730 (Dell 0H21J3, Intel Xeon E5-2630 v3,
130977 MiB RAM, DDR4-1867) with Broadcom BCM57416 (`14e4:16d8` revision 01,
`01:00.0`, bnxt) and BCM5720 (`14e4:165f` revision 00, `05:00.0`, tg3)
selected simultaneously. Both receivers saw matching MTLOG streams;
`ts=2358.9 ev=pass_end pass=0 errors=0 status=pass` was followed by
`ts=9512.6 ev=pass_end pass=1 errors=0 status=pass`, with `lost=0`
throughout. In pass 0 the bit-fade test reported `jobs=0/2` at
`test=10 test_pct=88` and resumed five seconds later; the queue held its
records (`q=1 lost=0` at `test_end`).

Build `e1a66bc` (`9.10.e1a66bc`) ran a focused soak on a PowerEdge R730xd
(Dell 072T6D, Intel Xeon E5-2640 v3, 32673 MiB RAM, DDR4-1867) with the
i350 (`8086:1521` revision 01, `01:00.0`) and X550 (`8086:1563` revision 01,
`02:00.0`) selected together; only tests 3 and 10 were enabled. For more
than 4700 s both receivers reported progress in real time through the bus
stress and bit-fade tests, with no test-time pile-ups. The earlier X550
stall was the fixed-lifetime ARP entry expiring during long quiet phases;
refreshing a used entry keeps the log path flowing.

IntelX now has full-pass physical coverage with 82599 and X540-AT2 as recorded
below; tg3, bnxt and Marvell have physical coverage as noted above and
below, and there is no QEMU model for AQtion.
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

Build `e07c2ae` (`9.10.e07c2ae`) completed passes 0 and 1 with zero errors
on an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4, 262016 MiB RAM,
DDR4-2397) with tg3 BCM5719 (`14e4:1657` revision 01 at `03:00.0`), RTL8126
(`10ec:8126` revision 01 at `41:00.0`), AQC107S (`1d6a:87b1` revision 02 at
`47:00.0`) and AQC113 (`1d6a:04c0` revision 03 at `4a:00.0`) selected
simultaneously; pass 1 ended at
`ts=5689.8 ev=pass_end pass=1 errors=0 status=pass` and pass 2 started. The
first hour of MTLOG was not captured. All four interfaces reported
`state=2 link=1`. Early losses were limited to the link/ARP window: AQC113
logged `lost=3 loss_ts=6.2 dup=1`, tg3 logged `lost=5 loss_ts=7.1`, and
AQC107 logged `dup=2`. The tg3 bring-up failure remains intermittent and did
not reproduce in this run.

A long four-target run with build `e07c2ae` (`9.10.e07c2ae`, RTC
2026-12-09 13:41:38) on the ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640,
8126 MiB DDR3-1333 ECC RAM) selected RTL8111C (`10ec:8168` revision 02 at
`02:00.0`), Intel 82574L (`8086:10d3` revision 00 at `03:00.0`), DGE-528T
(`1186:4300` revision 10 at `05:06.0`) and SK-9521 (`1148:4320` revision 18
at `05:07.0`); the unsupported `1969:1063` controller at `04:00.0` was
enumerated. Passes 0 through 4 completed with zero errors (`ts=1070.4`,
`ts=4223.5` and `ts=13681.9 ev=pass_end ... status=pass`), and pass 5
started. The RTL8111C initially reported `link=0` and logged `netlinkup` at
`link_ms=3237`; the other three linked at 3.3 s. Occasional `txerr` appeared
on every interface (by pass 4: 27 RTL8111C, 8 82574L, 64 DGE-528T and 20
SK-9521), but retries kept all four MTLOG streams synchronized. SK-9521
logged the only loss (`lost=1 loss_ts=3.2`), from the startup queue fill
before its link came up; its queue held 26 records at the first test
boundary and drained afterwards.

Build `4548772` (`9.10.4548772`, RTC 2026-12-09 19:20:48) completed five
passes on the same ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB
DDR3-1333 ECC RAM) with RTL8111C (`10ec:8168` revision 02 at `02:00.0`),
Intel 82574L (`8086:10d3` revision 00 at `03:00.0`), DGE-528T
(`1186:4300` revision 10 at `05:06.0`) and SK-9521 (`1148:4320` revision 18
at `05:07.0`) selected; the unsupported `1969:1063` controller at `04:00.0`
was enumerated. All four linked at 3.2 s, MTLOG remained continuous, and
`ts=13681.9 ev=pass_end pass=4 errors=0 status=pass` was followed by
`ev=done passes=5 status=pass`. The RTL8111C and DGE-528T each accumulated
122 `txerr` and SK-9521 66, while the 82574L stayed at 0; retries kept the
streams synchronized, and every interface reported `lost=0` with
`loss_ts=?`.

Build `d717398` (`9.10.d717398`, RTC 2026-12-10 21:04:49) completed passes 0
and 1 with zero errors on an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4,
262016 MiB RAM, DDR4-2397) with four targets selected simultaneously:
Broadcom BCM5719 (`14e4:1657` revision 01 at `03:00.0`, the first of its four
functions), Intel 82571EB/82571GB (`8086:105e` revision 06 at `07:00.0`),
Intel 82599ES (`8086:10fb` revision 01 at `0a:00.0`, connected through a DAC
cable to another SFP+ NIC) and Marvell AQC107S (`1d6a:87b1` revision 02 at
`47:00.0`). RTL8126 (`10ec:8126` revision 01 at `41:00.0`) and AQC113
(`1d6a:04c0` revision 03 at `4a:00.0`) were enumerated but not selected.
`ts=1878.3 ev=pass_end pass=0 errors=0 status=pass` and
`ts=7454.7 ev=pass_end pass=1 errors=0 status=pass` were followed by pass 2,
which was then stopped with Esc at `ts=7703.5` during test 4. The BCM5719
linked last (`ts=7.1 ev=netlinkup pci=0000:03:00.0 id=14e4:1657 driver=tg3
link_ms=7156`) and was the only interface to lose records (`lost=4` with
`loss_ts=?`); the 82571EB/82571GB and 82599ES each recorded one transient
`txerr` and AQC107S none, while the Intel and Marvell interfaces reported
`lost=0`.

Cable pull tests during pass 2 test 3 disconnected and reconnected every
link: BCM5719 at `ts=7511.6`/`7519.8`, 82571EB/82571GB at
`7540.7`/`7555.9` and `7575.2`/`7585.9`, 82599ES at `7589.4`/`7609.2`, and
AQC107S at `7671.1`/`7687.0`; the BCM5719 also logged an up event at
`7477.7`, at the start of the test. All links recovered and testing
continued at `jobs=4/4`; no further records were lost, all four interfaces
reported `state=2 link=1` with `linkdrop=0` after the pulls, and the final
`txerr` counts stayed at 0, 1, 1 and 0.

Build `75f5869` (`9.10.75f5869`, RTC 2026-12-13 10:59:27), a `NET_RX=0`
image with static next-hop MACs, completed pass 0 with zero errors on an
ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB DDR3-1333 ECC RAM).
The selected interfaces were RTL8111C (`10ec:8168` revision 02 at `02:00.0`),
Intel 82574L (`8086:10d3` revision 00 at `03:00.0`), DGE-528T
(`1186:4300` revision 10 at `05:06.0`) and SK-9521 (`1148:4320` revision 18
at `05:07.0`); the unsupported `1969:1063` controller at `04:00.0` was
enumerated. All four reported `link=1` at 3.2 s. Pass 0 ended at
`ts=1070.3 ev=pass_end pass=0 errors=0 status=pass`; the excerpt ends during
pass 3 at `ts=7531.9` (test 5, 7% of pass 3).
Every interface reported `nbr=1 arp=0 arpmiss=0`, `rxdrop=0 rxother=0` and
`lost=0` throughout; a netdiag snapshot followed every test end, and all four
receivers produced identical output including the initial version line.
The RTL8111C and DGE-528T each accumulated 26 `txerr` by the end of pass 0 and SK-9521
12, while the 82574L stayed at 0; retries kept the streams synchronized, with
no actual record loss. `txwait=181/182` appeared only at the initial and
pass-restart link edges and returned to 0 during the tests.

Build `75f5869` (`9.10.75f5869`, RTC 2026-12-13 13:11:15), the `NET_RX=1`
counterpart of that run, selected the same four static-MAC targets on the
same ASUSTeK M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB DDR3-1333 ECC RAM):
RTL8111C (`10ec:8168` revision 02 at `02:00.0`), Intel 82574L (`8086:10d3`
revision 00 at `03:00.0`), DGE-528T (`1186:4300` revision 10 at `05:06.0`)
and SK-9521 (`1148:4320` revision 18 at `05:07.0`); the unsupported
`1969:1063` controller at `04:00.0` was enumerated. All four reported
`link=1` at 3.2 s. The static targets bypassed RX as intended: the 82574L
RCTL word stayed zero, the Realtek CR words showed transmitter-only operation
(`00200004` at start, `00840004`/`04840004` at pass end), and the Intel RX
DMA words were zero. Every interface reported `nbr=1 arp=0 arpmiss=0`,
`rxdrop=0 rxother=0` and `lost=0`; a netdiag snapshot followed every test end.
Pass 0 ended at `ts=1070.3 ev=pass_end pass=0 errors=0 status=pass`, and the
excerpt ends during pass 6 at `ts=16988.5` (test 5, 7% of pass 6). The RTL8111C
and DGE-528T each accumulated 26 `txerr` by the end of pass 0 and SK-9521 12,
rising to 160/160/83 by `ts=16979.9`, while the 82574L stayed at 0; retries
absorbed the errors with no record loss. `txwait` was 181/183 at
the initial edge and 200/180 at the pass boundary, and 0 during tests.

A later four-target run with build `463c409` (`9.10.463c409`, RTC
2026-12-13 19:23:23) on the same ASUSTeK M4A78LT-M-LE produced output only
from RTL8127 and RTL8169SC, and is recorded as a partial failure. The selected
targets were RTL8127 (`10ec:8127` revision 05 at `02:00.0`), BCM5751
(`14e4:165a` revision 00 at `03:00.0`, tg3), Netgear GA311 RTL8169S
(`10ec:8169` revision 10 at `05:06.0`) and RTL8169SC (`10ec:8169` revision 10
at `05:07.0`); the unsupported `1969:1063` controller at `04:00.0` was
enumerated. The RTL8127 and BCM5751 reported `link=1` at 3.2 s, and the
RTL8169SC also ran with `link=1`, but the GA311 was rejected at prepare
(`selected=0 state=0 skip=3`) and produced no output. The BCM5751 reported
`state=2 link=1` and `nbr=1 arp=0`, but produced no output at all: its `txerr`
grew from 0 to 13 by `ts=6.6`, 135 by `ts=40.8`, 177 by `ts=54.3` and 3209 by
`ts=1070.8`, while `q` reached 36 and `lost` reached 69 at test 10 and 80 at
`pass_end`; pass 1 then reported 93 lost by its first test end and 105 by
test 2. RTL8127 and RTL8169SC each accumulated 26 `txerr` with `lost=0` and
kept producing netdiag records. Pass 0 still completed with zero memory
errors at `ts=1070.8 ev=pass_end pass=0 errors=0 status=pass`, so the failure
is in the network paths, not the memory test. Both BCM5751 and GA311/RTL8169S
had worked in earlier runs. The tg3 failure was traced to
`RDMAC_MODE_ENABLE` being gated with the RX path: RDMAC also reads TX
descriptors, so it is now enabled unconditionally and a hardware retest is
pending. The GA311/RTL8169S prepare failure was a PCI 2.2 device doing what
its specification requires: "Interrupt Disable" is a PCI 2.3 Command-register
bit (bit 10), and in PCI 2.2 the upper half of the Command register is
reserved, so the GA311 hardwires it to zero. A Linux `setpci` probe on the
same card, run from the host that had taken over after the 30-pass run,
read the original command word as `0117` (I/O, memory, bus master, MWI and
SERR decode, no INTx disable). Writing `0500` — exactly the word the driver
claims a controller with — read back as `0100` on the GA311
(`10ec:8169` revision 10 at `05:06.0`): the active bits cleared, bit 10 did
not. The identical write on the NW-100/RTL8169SC at `05:07.0` read back as
`0500`, and both devices were restored to `0117` afterwards. The prepare
path had accepted the same GA311 under build `e70fd35`, which only required
the active bits to clear; the INTx-disable readback was added later and
rejected compliant older hardware at `skip=3`. The readback is now
best-effort, the active bits remain mandatory, and the driver masks the
chip's own interrupt sources at open, which is also the only INTx control a
PCI 2.2 device offers. A hardware retest with GA311 and NW-100 is pending.

Build `d1bd22d` (`9.10.d1bd22d`, RTC 2026-12-13 23:56:39), the same networking
code as this tree plus a temporary debug `maxpasses=4` hard-code, was a
`NET_RX=1` image whose targets all had explicit next-hop MACs. It selected four
interfaces on an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4, 262016 MiB RAM,
DDR4-2397) with the compact device syntax `pci:d[1236]f0`: Broadcom BCM5719
(`14e4:1657` revision 01 at `03:00.0`, tg3), RTL8111F (`10ec:8168` revision 07
at `04:00.0`), Intel 82571EB/82571GB (`8086:105e` revision 06 at `07:00.0`) and
Marvell AQC107S (`1d6a:87b1` revision 02 at `47:00.0`). The unselected
controllers were BCM5719 functions 1-3 at `03:00.1`-`03:00.3`, the 82599ES pair
(`8086:10fb` revision 01 at `0a:00.0`/`0a:00.1`), RTL8126 (`10ec:8126` revision
01 at `41:00.0`) and AQC113 (`1d6a:04c0` revision 03 at `4a:00.0`); those
groups occupied `d4`, `d5` and `d7`, so `d6f0` resolved to the AQC107S. All
four targets reported `state=2 link=1` at 4.1 s. Every netdiag record reported
`mode=0 nbr=1 arp=0 arpmiss=0 arpdrop=0` with `rxdrop=0 rxother=0 linkdrop=0`,
confirming that static next hops keep every interface off the RX path in a
`NET_RX=1` build. The BCM5719 held `txerr=0`, `q=1` and `lost=0` through the
excerpt, consistent with the unconditional `RDMAC_MODE_ENABLE` fixing the TX
starvation that build `463c409` hit on the BCM5751. The RTL8111F accumulated 7
`txerr` by the first test end and 16 by the fourth, the 82571EB/82571GB stayed
at 1 and the AQC107S at 0; retries kept the four streams synchronized. The
captured excerpt ends during pass 0 test 5 at `ts=124.4` (4% of pass 0), so a
completed pass with this combination is still pending.

Build `74c7910` (`9.10.74c7910`), which flushes log events more frequently
from `log_event()`, ran three four-target configurations on an ASUSTeK
M4A78LT-M-LE (AMD Athlon II X4 640, 8126 MiB DDR3-1333 ECC RAM). The first,
selecting RTL8111C (`10ec:8168` revision 02 at `02:00.0`), Intel 82574L
(`8086:10d3` revision 00 at `03:00.0`), DGE-528T (`1186:4300` revision 10 at
`05:06.0`) and SK-9521 (`1148:4320` revision 18 at `05:07.0`), remained OK
for more than two passes. The second, selecting RTL8127 (`10ec:8127` revision
05 at `02:00.0`), BCM5751 (`14e4:165a` revision 00 at `03:00.0`, tg3),
Netgear GA-311 RTL8169S (`10ec:8169` revision 10 at `05:06.0`) and a generic
RTL8169SC (`10ec:8169` revision 10 at `05:07.0`), completed all four passes
(`ts=10538.1 ev=done passes=4 status=pass`). The third selected RTL8125
(`10ec:8125` revision 05 at `02:00.0`, its first physical hardware run),
BCM5751, GA-311 RTL8169S and RTL8139C (`10ec:8139` revision 10 at `05:07.0`).
RTL8125, BCM5751 and GA-311 remained operational, but the RTL8139C failed: it
was detected by the Realtek driver in legacy mode yet reported
`selected=0 state=3 link=1` (`state=3` is `NET_FAILED`), produced no output,
and accumulated `records_lost` while the other targets continued. The memory
test still passed its completed tests with zero errors.

A rerun of the same four-target configuration with the legacy-mode poll fix
(build `f84d042`, version `9.10.f84d042`, RTC 2026-12-18 20:49:16) completed
all four passes on the same ASUSTeK M4A78LT-M-LE. The image was `NET_RX=1`,
but every target received an explicit next-hop MAC, so the receive path
remained effectively unused. RTL8125, BCM5751, GA-311 RTL8169S and RTL8139C
all reported `selected=1 state=2 link=1` at 3.2 s; the RTL8139C stayed in
legacy mode (`diag[0]=00000001`) with its TX counters advancing, `lost=0`
throughout, and `ts=10531.5 ev=done passes=4 status=pass`. This confirms the
wrapper poll fix keeps the descriptor-less legacy RTL8139 path operational
without affecting the other Realtek or tg3 targets.

Build `f84d042` (`9.10.f84d042`), again a `NET_RX=1` image whose four targets
all used explicit next-hop MACs (so the receive path was bypassed; netdiag
reported `mode=0 nbr=1 arp=0 arpmiss=0`), completed two four-target runs on
an HP ProLiant DL560 Gen9 (Intel Xeon E5-4669 v4, 262016 MiB RAM,
DDR4-2397). The first selected Broadcom BCM5719 (`14e4:1657` revision 01 at
`03:00.0`, tg3), RTL8111F (`10ec:8168` revision 07 at `04:00.0`), Intel
82571EB/82571GB (`8086:105e` revision 06 at `07:00.0`) and RTL8126
(`10ec:8126` revision 01 at `41:00.0`). All four reported
`selected=1 state=2 link=1` at 4.0 s, with `txerr=0` and `lost=0` throughout.
Pass 0 completed with zero errors at
`ts=1874.0 ev=pass_end pass=0 errors=0 status=pass`, pass 1 at `ts=7451.8`,
and the run ended with `ts=7451.8 ev=done passes=2 status=pass`.

The second run selected BCM5719 (`14e4:1657` revision 01 at `03:00.0`, tg3),
Intel 82599 (`8086:10fb` revision 01 at `0a:00.0`, SFP+ with a DAC cable,
intelx), AQC107S (`1d6a:87b1` revision 02 at `47:00.0`, marvell) and AQC113
(`1d6a:04c0` revision 03 at `4a:00.0`, marvell). Intel 82599 and AQC107S
reported `link=1` at 4.0 s, while AQC113 logged
`ts=7.2 ev=netlinkup pci=0000:4a:00.0 id=1d6a:04c0 driver=marvell link_ms=7230`.
The other three targets held `txerr=0` and `lost=0`. Pass 0 completed with
zero errors at `ts=1873.6 ev=pass_end pass=0 errors=0 status=pass`, and the
excerpt reaches pass 1 test 7 at `ts=3372.0`. AQC113 retained the five early
`records_lost` seen while its slow uplink was coming up (`lost=5` from
`ts=30.1` onward), matching the previously observed early-loss behavior.

A single-pass control run on the same build (`f84d042`, version
`9.10.f84d042`, RTC 2026-12-19 01:02:49) and the same ASUSTeK M4A78LT-M-LE
used an all-Realtek target set: RTL8111C (`10ec:8168` revision 02 at
`02:00.0`), RTL8125 (`10ec:8125` revision 05 at `03:00.0`), RTL8139
(`10ec:8139` revision 10 at `05:06.0`) and GA-311 RTL8169S (`10ec:8169`
revision 10 at `05:07.0`). The image was `NET_RX=1` with explicit next-hop
MACs, and netdiag reported `mode=0 nbr=1 arp=0 arpmiss=0`. All four reported
`selected=1 state=2 link=1` at 3.2 s, held `txerr=0` and `lost=0` throughout,
and pass 0 completed with zero errors at
`ts=1070.7 ev=pass_end pass=0 errors=0 status=pass`.

A control run on the same build (`f84d042`, version `9.10.f84d042`, RTC
2026-12-19 01:26:13) and the same ASUSTeK M4A78LT-M-LE selected Intel 82574L
(`8086:10d3` revision 00 at `02:00.0`), RTL8127 (`10ec:8127` revision 05 at
`03:00.0`), SK-9521 (`1148:4320` revision 18 at `05:06.0`) and DGE-528T
(`1186:4300` revision 10 at `05:07.0`), reversing the PCIe/PCI slot ordering
of some earlier runs. The image was `NET_RX=1` with explicit next-hop MACs
(`mode=0 nbr=1 arp=0`). All four reported `selected=1 state=2 link=1` at
3.2 s, held `txerr=0` and `lost=0` throughout, and pass 0 completed with
zero errors at `ts=1070.1 ev=pass_end pass=0 errors=0 status=pass`; pass 1
then started and reached test 3 at `ts=1082.2` with `errors=0`.

A `NET_RX=1` run on build `f84d042` (`9.10.f84d042`, RTC 2026-12-19
17:31:10) on an HP ProLiant DL380 Gen9 (Intel Xeon E5-2667 v4, 130944 MiB
RAM, DDR4-2397) selected BCM5719 (`14e4:1657` revision 01 at `02:00.0`,
tg3) in RX-less mode with an explicit target MAC, and BCM57416 (`14e4:16d8`
revision 01 at `04:00.0`, bnxt) in RX mode. BCM5719 reported
`selected=1 state=2 link=1` at 3.0 s with `lost=0`. BCM57416 started at
`link=0` because its switch-side cable was not plugged in initially, then
logged `ts=113.9 ev=netlinkup pci=0000:04:00.0 id=14e4:16d8 driver=bnxt
link_ms=113922`; the delayed link resulted in a loss of 3 packets on that
target (`lost=3`). Both targets held `txerr=0`, completed pass 0 with zero
errors at `ts=2659.8 ev=pass_end pass=0 errors=0 status=pass`, and completed
pass 1 with zero errors at
`ts=10679.0 ev=pass_end pass=1 errors=0 status=pass`; pass 2 was in progress
in the excerpt.

Build `a8e6817` (`9.30.a8e6817`, RTC 2026-12-20 18:37:49) completed a full
first pass with zero errors on a Dell PowerEdge R820 (Dell Inc. `0RN9TC`
motherboard, Intel Xeon E5-4627 v2 at 3.30 GHz, 262081 MiB RAM, DDR3-1867)
with one interface of a 2 x BCM5720 NIC selected: BCM5720
(`14e4:165f` revision 00 at `01:00.0`, tg3). The other three functions
(`01:00.1`, `02:00.0` and `02:00.1`) were unselected. The selected interface
reported `state=2 link=1` at 3.6 s, with `nbr=1 arp=0 arpmiss=0 arpdrop=0`,
`txerr=0`, `rxdrop=0`, `rxother=0`, `linkdrop=0` and `lost=0` throughout.
Pass 0 completed at `ts=4621.7 ev=pass_end pass=0 errors=0 status=pass`, and
pass 1 then started and reached test 3 at `ts=4644.9` with `errors=0`.

Build `a8e6817` (`9.30.a8e6817`) also completed two passes in approximately
1 h 50 min on an ASUS RS904A (KGPX-Q32-QDR-1U) with 4 x AMD Opteron 6272
processors and 16 x 8 GB DDR3-1600, using one port of an Intel 82580 NIC.
This was a console-mode run without MTLOG capture; the netconsole output
displayed correctly in a `screen` session throughout the two passes.

Build `7c9651b` (`9.30.7c9651b`, RTC 2026-12-24 20:05:37) completed a
single-pass run with zero errors on an HP ProLiant DL560 Gen9 (Intel Xeon
E5-4669 v4, 262016 MiB RAM, DDR4-2397 CAS 17-17-17-39). It selected Broadcom
BCM5719 (`14e4:1657` revision 01 at `03:00.0`, tg3), Intel 82571EB/82571GB
(`8086:105e` revision 06 at `07:00.0`, intel), Intel 82599 (`8086:10fb`
revision 01 at `0a:00.0`, intelx) and Intel X540-AT2 (`8086:1528` revision 01
at `44:00.0`, intelx). The unselected controllers were BCM5719 functions 1-3,
the second 82571, 82599 and X540 functions, RTL8111F (`10ec:8168` revision 07
at `04:00.0`), RTL8126 (`10ec:8126` revision 01 at `41:00.0`), AQC107S
(`1d6a:87b1` revision 02 at `47:00.0`) and AQC113 (`1d6a:04c0` revision 03 at
`4a:00.0`). All four selected interfaces reported `selected=1 state=2 link=1`
at 4.0 s and `nbr=1 arp=0 arpmiss=0` with `txerr=0`, `rxdrop=0`, `rxother=0`,
`linkdrop=0` and `lost=0` throughout. Pass 0 ended at
`ts=1873.1 ev=pass_end pass=0 errors=0 status=pass`, followed by
`ts=1873.1 ev=done passes=1 status=pass`. This completes the physical retest
of the X540-AT2 2 MiB aperture after the MMIO mapping fix.

Build `7c9651b` (`9.30.7c9651b`, RTC 2026-12-24 21:06:34) completed a
second single-pass run with zero errors on the same DL560 Gen9. It selected
RTL8111F (`10ec:8168` revision 07 at `04:00.0`, realtek), RTL8126
(`10ec:8126` revision 01 at `41:00.0`, realtek), AQC107S (`1d6a:87b1`
revision 02 at `47:00.0`, marvell) and AQC113 (`1d6a:04c0` revision 03 at
`4a:00.0`, marvell). RTL8111F, RTL8126 and AQC107S reported
`selected=1 state=2 link=1` at 4.0 s; AQC113 reported `state=2 link=0`
initially and logged
`ts=7.1 ev=netlinkup pci=0000:4a:00.0 id=1d6a:04c0 driver=marvell link_ms=7116`.
AQC113 reported `lost=9` from `ts=30.0` through pass end, matching the usual
early loss while its slow link comes up; the other three selected interfaces
held `txerr=0` and `lost=0` throughout. Pass 0 ended at
`ts=1873.0 ev=pass_end pass=0 errors=0 status=pass`, followed by
`ts=1873.0 ev=done passes=1 status=pass`.

Build `5fb69441` (`9.30.5fb6944`, RTC 2026-12-26 23:46:15) completed a full
native first pass with zero errors on an HP ProLiant DL380 Gen9 (Intel Xeon
E5-2667 v4, 130944 MiB RAM, DDR4-2397 CAS 17-17-17-39) using the BCM57416
TX-only `NET_RX=0` path. It selected Broadcom BCM5719 (`14e4:1657` revision 01
at `02:00.0`, tg3) and BCM57416 (`14e4:16d8` revision 01 at `04:00.0`, bnxt).
Both reported `selected=1 state=2 link=1` at 3.0 s and `nbr=1 arp=0 arpmiss=0`
with `txerr=0`, `rxdrop=0`, `rxother=0`, `linkdrop=0` and `lost=0` throughout
pass 0. The BCM57416 diagnostic snapshot reported `chip_num=16d8`, and pass 0
ended with zero errors at
`ts=2662.1 ev=pass_end pass=0 errors=0 status=pass`. The supplied log continues
through pass 1 test 3 at `ts=3064.5` without `ev=done`.
