#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Measure image sections and runtime relocations without external ELF tools."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import sys


class Elf:
    def __init__(self, path):
        self.data = Path(path).read_bytes()
        if self.data[:4] != b'\x7fELF' or self.data[5] != 1:
            raise ValueError('expected a little-endian ELF image')
        self.bits = {1: 32, 2: 64}[self.data[4]]
        self.word = self.bits // 8
        header = self.unpack('HHIQQQIHHHHHH' if self.bits == 64 else 'HHIIIIIHHHHHH', 16)
        self.machine = header[1]
        offset, size, count, names = header[5], header[10], header[11], header[12]
        layout = 'IIQQQQIIQQ' if self.bits == 64 else 'IIIIIIIIII'
        if size != struct.calcsize('<' + layout) or not count or names >= count:
            raise ValueError('invalid section header table')
        sections = [self.unpack(layout, offset + i * size) for i in range(count)]
        strings = self.slice(sections[names][4], sections[names][5])
        self.sections = []
        for values in sections:
            name, kind, flags, address, position, length, link, info, alignment, entry = values
            self.sections.append(dict(name=self.string(strings, name), kind=kind, flags=flags,
                                      address=address, offset=position, size=length, link=link,
                                      entry=entry))

    def unpack(self, layout, offset):
        return struct.unpack('<' + layout, self.slice(offset, struct.calcsize('<' + layout)))

    def slice(self, offset, length):
        if offset < 0 or length < 0 or offset + length > len(self.data):
            raise ValueError('truncated ELF data')
        return self.data[offset:offset + length]

    @staticmethod
    def string(strings, index):
        if index >= len(strings):
            raise ValueError('invalid string offset')
        return strings[index:strings.index(b'\0', index)].decode('utf-8', errors='strict')

    def symbols(self):
        result = {}
        for section in self.sections:
            if section['kind'] not in (2, 11):
                continue
            strings_section = self.sections[section['link']]
            strings = self.slice(strings_section['offset'], strings_section['size'])
            for offset in range(0, section['size'], section['entry']):
                symbol = self.unpack('IBBHQQ' if self.bits == 64 else 'IIIBBH', section['offset'] + offset)
                name = self.string(strings, symbol[0])
                value, size, index = (symbol[4], symbol[5], symbol[3]) if self.bits == 64 else (symbol[1], symbol[2], symbol[5])
                if index and name:
                    result[name] = {'value': value, 'size': size}
        return result

    def report(self, image=None):
        relocations, relocation_bytes, slots = 0, 0, set()
        types = {}
        for section in self.sections:
            if not section['flags'] & 2 or section['kind'] not in (4, 9):
                continue
            rela = section['kind'] == 4
            expected = (24 if rela else 16) if self.bits == 64 else (12 if rela else 8)
            if section['entry'] != expected or section['size'] % expected:
                raise ValueError('invalid runtime relocation size')
            relocation_bytes += section['size']
            for offset in range(0, section['size'], expected):
                target, info = self.unpack('QQ' if self.bits == 64 else 'II', section['offset'] + offset)
                kind = info & (0xffffffff if self.bits == 64 else 255)
                relocations += 1
                types[str(kind)] = types.get(str(kind), 0) + 1
                if kind:
                    slots.add(target)
        # The loader follows DT_REL/DT_RELA. A /DISCARD/ mistake may leave
        # dynamic tags pointing at address zero despite a successful link.
        for section in self.sections:
            if section['kind'] != 6:
                continue
            tags = dict(self.unpack('QQ' if self.bits == 64 else 'II', section['offset'] + offset)
                        for offset in range(0, section['size'], self.word * 2))
            tag_address, tag_size = (7, 8) if self.bits == 64 else (17, 18)
            claimed = tags.get(tag_size, 0)
            if claimed != relocation_bytes:
                raise ValueError('runtime relocations referenced by dynamic tags were discarded')
            if claimed and not any(s['address'] == tags[tag_address] and s['kind'] in (4, 9) for s in self.sections):
                raise ValueError('dynamic relocation address does not name a relocation section')
        allowed = {3: 8, 62: 8, 183: 1027, 258: 3}.get(self.machine)
        if allowed is None or set(map(int, types)) - {0, allowed}:
            raise ValueError('runtime relocation type not handled by memtest')
        sections = {s['name']: s['size'] for s in self.sections if s['flags'] & 2}
        return dict(elf_bits=self.bits, elf_bytes=len(self.data), image_bytes=Path(image).stat().st_size if image else None,
                    sections=sections, allocated_bytes=sum(sections.values()),
                    runtime_relocations=relocations, runtime_relocation_bytes=relocation_bytes,
                    runtime_relocation_types=types, relocated_pointer_storage_bytes=len(slots) * self.word)


def reservations(cc, rx=0):
    """Compile hosted per-driver sizeof probes; selected-driver pages are calculated separately."""
    root = Path(__file__).resolve().parents[2]
    bits = struct.calcsize('P') * 8
    strip = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'
    common = [cc, '-std=gnu11', '-O1', '-DNET_HOSTED', '-DCONFIG_NETWORKING=1',
              f'-DCONFIG_NET_RX={rx}', f'-DARCH_BITS={bits}', '-I', str(root), '-I', str(root / 'system/net'),
              '-I', str(root / 'system/net/ipxe'), '-I', str(root / 'lib'),
              '-ffunction-sections', '-fdata-sections']
    probes = {
        'intel': ('intel_memtest', 'INTEL_MEMORY_BUDGET'),
        'realtek': ('realtek_memtest', 'REALTEK_MEMORY_BUDGET'),
        'skge': ('skge_memtest', 'SKGE_MEMORY_BUDGET'),
        'sky2': ('sky2_memtest', 'SKY2_MEMORY_BUDGET'),
        'tg3': ('tg3_memtest', 'TG3_MEMORY_BUDGET'),
        'bnxt': ('bnxt_memtest', 'BNXT_MEMORY_BUDGET'),
        'intelx': ('intelx_memtest', 'INTELX_MEMORY_BUDGET'),
        'marvell': ('marvell_memtest', 'MARVELL_MEMORY_BUDGET'),
    }
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        size_file = temp / 'sizes.c'
        size_file.write_text('#include <stdio.h>\n#include "core.h"\n#include "netconsole.h"\n'
                             'int main(void) { printf("%zu %zu\\n", sizeof(net_interface_t), sizeof(net_queue_t)); return 0; }\n')
        size_binary = temp / 'sizes'
        subprocess.run([*common, str(size_file), '-o', str(size_binary)], check=True)
        interface, queue = map(int, subprocess.check_output([str(size_binary)]).split())
        sizes = {}
        budgets = {}
        for name, (base, budget_name) in probes.items():
            if rx == 0 and name == 'bnxt':
                continue
            source = temp / f'{name}.c'
            source.write_text(
                '#include <stdio.h>\n'
                f'#include "drivers/{name}/{base}.h"\n'
                f'#include "drivers/{name}/{base}.c"\n'
                f'int main(void) {{ printf("%zu %zu\\n", {base}_memory_size(), {budget_name}); return 0; }}\n')
            binary = temp / name
            subprocess.run([*common, str(source), strip, '-o', str(binary)], check=True)
            sizes[name], budgets[name] = map(int, subprocess.check_output([str(binary)]).split())
    rounded = lambda n: (n + 4095) // 4096 * 4096
    per_interface = {}
    for name in sizes:
        console = rounded(interface + sizes[name])
        log = rounded(interface + sizes[name] + queue)
        per_interface[name] = dict(driver_bytes=sizes[name], budget_bytes=budgets[name],
                                   console_arena_bytes=console, log_arena_bytes=log,
                                   within_budget=console <= budgets[name] and log <= budgets[name])
    return dict(hosted_pointer_bits=bits, rx=rx, shared_runtime_pages=1,
                per_interface=per_interface,
                mmio='metadata plus one 4 KiB split table per boundary/register 2 MiB block, allocated on demand; see test_mmio')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('--image', type=Path)
    parser.add_argument('--baseline', type=Path)
    parser.add_argument('--expect-disabled', action='store_true')
    parser.add_argument('--reservations', action='store_true')
    parser.add_argument('--cc', default='cc')
    args = parser.parse_args()
    elf = Elf(args.elf)
    result = elf.report(args.image)
    rx = 0
    if args.image:
        config = args.image.parent / 'network_config.h'
        if config.is_file():
            for line in config.read_text().splitlines():
                fields = line.split()
                if fields[:2] == ['#define', 'CONFIG_NET_RX'] and len(fields) == 3:
                    rx = int(fields[2])
    if args.expect_disabled and any(name.startswith(('net_', 'intel_memtest_start', 'realtek_memtest_start', 'skge_memtest_start', 'sky2_memtest_start', 'tg3_memtest_start', 'bnxt_memtest_start', 'intelx_memtest_start', 'marvell_memtest_start')) for name in elf.symbols()):
        raise SystemExit('disabled image contains networking symbols')
    if args.baseline:
        baseline = Elf(args.baseline).report()
        result['delta'] = {key: result[key] - baseline[key] for key in ('allocated_bytes', 'runtime_relocations', 'runtime_relocation_bytes', 'relocated_pointer_storage_bytes')}
    if args.reservations:
        result['reservation_model'] = reservations(args.cc, rx)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
