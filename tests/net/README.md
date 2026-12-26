# Networking validation

Run hosted fixtures independently of any architecture build:

```sh
make -C tests/net check
make -C tests/net sanitize CC=clang
python3 tests/net/check_provenance.py
python3 tests/net/check_provenance.py --upstream /path/to/pinned/ipxe
python3 tests/net/upstream_diffs.py
```

The suites exercise numeric PCI discovery, resource rollback and malformed
capability/BAR fixtures; memory-map/heap/DMA bounds; UC aliases and neighbouring
RAM; parser limits; independent packet checksum fixtures; serial MTLOG bytes;
queue overflow and locking; ownership, relocation, deadlines and stop failures;
ANSI rendering and publication order. The re-imported Intel, IntelX and Realtek
fixtures model register and ring behavior; Intel also checks legacy and 82576
advanced descriptors plus MDIC autonegotiation, while Realtek checks
RTL8125/RTL8126/RTL8127 matching, BAR sizing, RTL8127 bring-up and diagnostics.
The tg3, skge, sky2 and bnxt fixtures keep match, budget and failure-path
coverage, and all four also check their driver diagnostic snapshots; the bnxt
fixture also runs with `NET_RX=0` to check the BCM57416-only match restriction
and reduced RX-less arena. Marvell
additionally checks AQC107/AQC113 diagnostics without emulating a full device.
Normal hosted assertions are used. The MTLOG version fixture is generated from
`app/version.h`, so no architecture-generated header is required. Diagnostic
snapshots are built only for drivers listed in `NET_DRIVERS_DIAGS`; the
generated list must be a subset of `NET_DRIVERS` and is empty by default, in
which case the per-interface diagnostic storage is compiled out.

The provenance check validates the lock, GPL/BSD notices, imported-file
mapping and tg3 firmware exclusion. With `--upstream`, it also compares the original source
bytes to the recorded SHA256 hashes. It never downloads or executes upstream
code itself. `upstream_diffs.py` regenerates the review diffs and README under
`networking_work/upstream-diffs/` from the pinned `ipxe/` tree.

For integration, build an x86 image and run QEMU's loopback socket network.
`tools/mtqemu.py net` uses the reusable `PacketServer` from `tools/mtnet.py`;
physical captures use the passive `tools/mttrace.py network` instead:

```sh
make -C build/x86_64 NETWORK=1 NET_RX=1 NET_DRIVERS="intel realtek skge"
python3 tools/mtqemu.py net --image build/x86_64/mt86plus \
  --elf build/x86_64/memtest_shared --output-dir /tmp/e1000-log
python3 tools/mtqemu.py net --image build/x86_64/mt86plus \
  --elf build/x86_64/memtest_shared --nic rtl8139 --net-mode console \
  --output-dir /tmp/realtek-console
python3 tools/mtqemu.py net --image build/x86_64/mt86plus \
  --elf build/x86_64/memtest_shared --net-targets 2 --net-gateway \
  --output-dir /tmp/multiple-log
python3 tools/mtqemu.py net --image build/x86_64/mt86plus \
  --elf build/x86_64/memtest_shared --nic e1000e --net-iommu --net-pcap \
  --net-trace --output-dir /tmp/e1000e-iommu
make -C build/x86_64 NETWORK=1 NET_DRIVERS=intel
python3 tools/mtqemu.py net --image build/x86_64/mt86plus \
  --elf build/x86_64/memtest_shared --nic e1000e --net-static \
  --output-dir /tmp/e1000e-rxless
```

The last pair uses the receive-less default (`NET_RX=0`); such images require
`--net-static` because ARP is unavailable.

The test boots with `--bootmode kernel` by default and uses
`-accel tcg,split-wx=on` (override with `--accel`). `--nic` accepts `e1000`,
`e1000e`, `igb` and `rtl8139`; `e1000e` and `igb` select `q35`. `--net-iommu` adds
QEMU's `intel-iommu`, which exposes a real DMAR table and exercises the parser
and the translation-disabled path. `--net-pcap` writes `capture-nN.pcap`,
`--net-trace` writes `trace.log` by default (optional output path), and
`--keep-dumps` takes periodic screendumps under
`dumps/`.

Use the corresponding i586 paths for a 32-bit image. The harness runs with two
emulated CPUs in sequential mode to exercise polling ownership changes. It
answers ARP, checks actual Ethernet/IP/UDP bytes and zero padding, compares log
datagrams to serial bytes, and requires the final record and maxpasses reboot.
Console cases run for at least twelve seconds, check complete independently
positioned ANSI datagrams and retain them for terminal replay. Hardware
breakpoints on `net_resume` establish service at two resident image addresses;
no software breakpoint bytes are copied into the relocated image. Supplying
`--elf` is required to claim this relocation check. RX/TX ownership during
suspend and failed-stop quarantine are additionally covered by hosted tests.

Outputs are `result.json`, `frames.bin` (network-order length-prefixed Ethernet
frames), `udp.bin`, `serial.log`, `qemu.stderr`, optional `capture-nN.pcap` and
`trace.log`. These are emulation results, not physical-adapter evidence. QEMU
does not emulate the imported tg3, skge, intelx, sky2, bnxt or marvell drivers,
or RTL8125/RTL8126/RTL8127.

For a physical or VFIO NIC, use `tools/mttrace.py network` on the peer; it is
passive and relies on the host OS/router for ARP:

```sh
python3 tools/mttrace.py network --bind 192.0.2.1 --port 6666 \
  --source-ip 192.0.2.2 --output /tmp/net-hw
```

Measure a saved enabled ELF against a saved disabled baseline:

```sh
python3 tests/net/footprint.py build/x86_64/memtest_shared \
  --image build/x86_64/mt86plus --baseline /tmp/disabled.elf --reservations
python3 tests/net/footprint.py /tmp/disabled.elf --expect-disabled
```

`--reservations` also reports each driver's per-interface budget and whether
the console/log arena fits it.

CI preserves the four ordinary disabled builds and adds GCC/Clang sanitizer
runs, a two-architecture/nine-profile enabled matrix, reverse configuration
switches without cleaning, upstream hash checks and QEMU captures.

Local macOS validation uses Clang's Linux targets, LLD and GNU objcopy/size/nm.
Its temporary build copy explicitly encodes the identical i586 short startup
jump for LLVM's assembler, uses `nm -D` when LLD discards the ordinary symbol
table, and removes AArch64 staging-only ELF PHDR assignments while retaining
section addresses and the flat PE layout. Output directories are precreated
for older Apple Make's pattern-rule selection. These adapters are outside the
production tree; GCC/Linux CI is the native build route.
