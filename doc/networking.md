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
out of the DMA rings and the stack. bnxt is not available with `NET_RX=0`: its
firmware-driven RX bring-up cannot yet be skipped, so selecting bnxt in an
RX-less build is rejected at configuration time. Use `NET_RX=1` when ARP or a
bnxt controller must be supported.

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
carrier state.

Controllers selected in `NET_DRIVERS_DIAGS` emit an additional `ev=net` record
after the inventory line. It repeats `pci`, `id` and `driver`, then carries
`diag` as 16 comma-separated, zero-padded 32-bit hexadecimal words. The record
is omitted when every word is zero. For `intel`, the words cover driver flags,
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
discarding the configured MAC. Targets with a configured MAC do not answer
ARP requests. Dynamic targets answer, but replies are spaced at least 100 ms
apart per interface and are suppressed while the transmit path is backing
off, so a peer cannot use the host as an ARP reflector. The compact `@MAC`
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
with comma-separated driver names and explicit empty values for either list. A compile-time assertion keeps this record within the
`slog_buf` payload limit. Each network log target has thirty-two queued
records. Overflow drops new records and emits a cumulative
`MTLOG ts=... ev=net_loss records=N` once transmission becomes possible. UDP does
not acknowledge delivery; an unavailable receiver cannot block RAM testing.
`maxpasses=N` applies when a serial or network log sink is configured: a
final `ev=done` record and bounded drain precede reboot.

## Memory ownership and limitations

Only selected controllers allocate storage. PCI resources are validated and
quiesced before BAR sizing. Complete decoded MMIO apertures are excluded
from RAM testing while neighbouring RAM remains testable. Heap descriptors
are refreshed before the first pinned SMP/USB allocation. Physical capacity
reporting remains independent of testable/reserved pages.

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
`footprint.py` reports the exact counts for the build under test. The following
64-bit arena budgets include interface state, alignment allowance and, for log
mode, thirty-two records:

| Driver | Console arena | Log arena | Budget |
|---|---:|---:|---:|
| Intel | 84 KiB | 92 KiB | 96 KiB |
| Realtek | 84 KiB | 92 KiB | 96 KiB |
| skge | 80 KiB | 88 KiB | 96 KiB |
| sky2 | 88 KiB | 100 KiB | 100 KiB |
| tg3 | 128 KiB | 136 KiB | 144 KiB |
| bnxt | 84 KiB | 92 KiB | 128 KiB |
| Intel 10G | 84 KiB | 92 KiB | 96 KiB |
| Marvell AQtion | 80 KiB | 88 KiB | 96 KiB |

Add one shared runtime page, MMIO metadata pages and one 4 KiB table per
boundary/register 2 MiB block needing a split. Reservations occur on demand;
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

Hosted mocks and emulated output validate software paths; they cannot establish
physical hardware coverage. A physical test report must
identify PCI vendor/device ID, revision, adapter/board model, firmware boot
mode and toolchain, and retain packet captures across relocation, link loss,
master changes and reboot. QEMU covers Intel e1000/e1000e/igb and Realtek
rtl8139; RTL8125/RTL8126/RTL8127 support is build/hosted only. A full first pass
completed with zero errors for RTL8168 (`10ec:8168` revision 06) in an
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
Preliminary physical coverage exists for sky2 on a Marvell 88E8055
(`11ab:4363` revision 13) in a Samsung R510/P510: link detection, interface
selection and MTLOG startup were verified. The first run exposed startup queue
loss caused by ARP retries before link-up; link-aware ARP and timestamped loss
reporting are now implemented. A control run at `fdfabd8` remained operational
for over one minute. A later cable-disconnected start lost two records as
expected and reported a timestamped `net_loss`; a full pass remains pending.
tg3, IntelX, bnxt and Marvell have build and hosted coverage only; there
is no QEMU model for AQtion.
