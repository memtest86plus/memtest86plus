#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regenerate the iPXE-to-memtest86+ driver diffs and their README."""
import argparse
import difflib
import hashlib
import json
from pathlib import Path
import subprocess

from check_provenance import LOCAL_PATHS, PIN


ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUTPUT = ROOT / 'networking_work' / 'upstream-diffs'
HISTORY_BASE = '157d811'

# The driver groups are intentionally ordered like the commit series.
GROUPS = {
    'intel.diff': ('intel', ['intel.c', 'intel.h']),
    'realtek.diff': ('realtek', ['realtek.c', 'realtek.h']),
    'skge.diff': ('skge', ['skge.c', 'skge.h']),
    'tg3.diff': ('tg3', ['tg3/tg3.c', 'tg3/tg3.h', 'tg3/tg3_hw.c',
                         'tg3/tg3_phy.c']),
    'sky2.diff': ('sky2', ['sky2.c', 'sky2.h']),
    'intelx.diff': ('intelx', ['intelx.c', 'intelx.h']),
    'bnxt.diff': ('bnxt', ['bnxt/bnxt.c', 'bnxt/bnxt.h',
                           'bnxt/bnxt_hsi.h']),
    'marvell.diff': ('marvell', ['marvell/aqc1xx.c', 'marvell/aqc1xx.h',
                                 'marvell/atl_hw.c', 'marvell/atl_hw.h',
                                 'marvell/atl2_hw.c', 'marvell/atl2_hw.h']),
    'mii.diff': ('mii', ['mii.c', '../../include/mii.h',
                         '../../include/ipxe/mii.h']),
}

HEADER_FILES = [
    'intel.h', 'realtek.h', 'skge.h', 'tg3/tg3.h', 'sky2.h', 'intelx.h',
    'bnxt/bnxt.h', 'bnxt/bnxt_hsi.h',
]

NOTES = """\
- Realtek's larger diff is expected: upstream SPI/NVO/MII code was replaced by
  the shared local EEPROM/MII helpers.
- tg3, skge, sky2, IntelX and bnxt keep upstream data paths; most local changes
  are compatibility includes, type/accessor adaptation, and header trimming.
- `bnxt.diff` is large mostly because it records the removal of unused HWRM
  definitions from `bnxt_hsi.h`.
- Marvell AQtion keeps the upstream header definitions; no header trimming was
  applied. Local changes add compatibility includes, static linkage, bounded A2
  firmware acknowledgement and the 16-buffer RX posting limit.
- Marvell AQtion has no QEMU model and no physical validation yet.
"""


def run(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def short(rev):
    return run('git', 'rev-parse', '--short', rev)


def history():
    try:
        return run('git', 'log', '--oneline', '--reverse', f'{HISTORY_BASE}^..HEAD').splitlines()
    except subprocess.CalledProcessError:
        return run('git', 'log', '--oneline', '--reverse', '-8').splitlines()


def is_dirty():
    return bool(run('git', 'status', '--porcelain', '--untracked-files=no'))


def read_text(path):
    return path.read_bytes().decode('latin-1')


def file_diff(upstream, local, upstream_name, local_name, pin_short, head_label):
    before = read_text(upstream).splitlines(keepends=True)
    after = read_text(local).splitlines(keepends=True)
    diff = list(difflib.unified_diff(
        before, after,
        fromfile=f'upstream/ipxe/{upstream_name} @ {pin_short}',
        tofile=f'memtest86+/{local_name} @ {head_label}',
        n=3,
    ))
    added = removed = 0
    in_hunk = False
    for line in diff:
        if line.startswith('@@'):
            in_hunk = True
        elif in_hunk and line.startswith('+'):
            added += 1
        elif in_hunk and line.startswith('-'):
            removed += 1
    return ''.join(diff), added, removed, len(before), len(after)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT,
                        help=f'diff output directory (default: {DEFAULT_OUTPUT})')
    args = parser.parse_args()

    provenance = json.loads((ROOT / 'system/net/provenance.json').read_text())
    pin = provenance['revision']
    if pin != PIN:
        raise SystemExit('provenance revision does not match the import pin')
    pin_short = pin[:7]
    head = short('HEAD')
    head_label = f'{head}-dirty' if is_dirty() else head
    output = args.output
    output.mkdir(parents=True, exist_ok=True)

    stats = []
    header_sizes = []
    table_rows = []
    for diff_name, (_, files) in GROUPS.items():
        chunks = [f'# iPXE {pin_short} -> memtest86+ {head_label}\n',
                  f'# upstream pin: {pin}\n\n']
        for upstream_name in files:
            local_rel = LOCAL_PATHS[upstream_name]
            upstream = ROOT / 'ipxe/src/drivers/net' / upstream_name
            local = ROOT / 'system/net' / local_rel
            digest = hashlib.sha256(upstream.read_bytes()).hexdigest()
            expected = provenance['upstream_sha256'][upstream_name]
            if digest != expected:
                raise SystemExit(f'upstream hash mismatch for {upstream_name}')
            diff, added, removed, upstream_lines, local_lines = file_diff(
                upstream, local, str(upstream.relative_to(ROOT / 'ipxe')),
                f'system/net/{local_rel}', pin_short, head_label)
            chunks.append(diff)
            stats.append((upstream_name, added, removed))
            if upstream_name in HEADER_FILES:
                header_sizes.append((Path(upstream_name).name, upstream_lines,
                                     local_lines))
            table_rows.append((diff_name, upstream_name, local_rel))
        (output / diff_name).write_text(''.join(chunks), encoding='latin-1')

    stats = sorted(stats)
    width = max(len(name) for name, _, _ in stats)
    stats_text = '\n'.join(f'{name:<{width}}  +{added} -{removed}'
                           for name, added, removed in stats)
    header_text = '\n'.join(f'| `{name}` | {upstream:,} | {local:,} |'
                            for name, upstream, local in header_sizes)
    file_text = '\n'.join(f'| `{diff_name}` | `{upstream}` | `{local}` |'
                          for diff_name, upstream, local in table_rows)
    history_text = '\n'.join(f'- `{line}`' for line in history())

    readme = f'''# iPXE vs memtest86+ driver diffs

Upstream pin: `{pin}`

Local HEAD: `{head_label}`

History after the infrastructure commits:

{history_text}

The diffs compare the upstream iPXE hardware sources with the locally adapted
and trimmed memtest86+ sources. The `*_memtest.c/.h` lifecycle shims are new
files, not upstream derivatives, and are not included here.

## Files

| Diff | Upstream | Local |
|---|---|---|
{file_text}

## Diff statistics

```text
{stats_text}
```

## Header trimming

The imported headers were reduced to the definitions actually reachable from
the adapted drivers:

| Header | Upstream lines | Local lines |
|---|---:|---:|
{header_text}

Hardware wire-format structures and exact register values were preserved.
Unused top-level definitions and comments were removed; the BNXT HSI and debug
header are deliberately minimized subsets.

## Hardware validation

Physical coverage currently includes RTL8168 (including the RX descriptor
validation build), sky2 88E8055, Intel 82571EB/82571GB, Broadcom BCM5719 and
preliminary Broadcom BCM5764M. Marvell AQtion remains build/hosted-only. See
`doc/networking.md` and `system/net/PROVENANCE.md` for the detailed test
reports.

## Notes

{NOTES}
'''
    (output / 'README.md').write_text(readme, encoding='utf-8')
    legacy = output / 'INDEX.md'
    if legacy.exists():
        legacy.unlink()
    print(f'wrote {len(GROUPS)} diffs and README.md to {output}')


if __name__ == '__main__':
    main()
