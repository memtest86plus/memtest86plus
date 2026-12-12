#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the import lock and optionally verify the exact downloaded upstream tree."""
import argparse
import hashlib
import json
from pathlib import Path
import re

PIN = '8a310fe62dba99269ce4e73e4f4b2f2ae9f8e83b'

LOCAL_PATHS = {
    'intel.c': 'drivers/intel/intel_hw.c',
    'intel.h': 'drivers/intel/intel_hw.h',
    'realtek.c': 'drivers/realtek/realtek_hw.c',
    'realtek.h': 'drivers/realtek/realtek_hw.h',
    'skge.c': 'drivers/skge/skge_hw.c',
    'skge.h': 'drivers/skge/skge_hw.h',
    'tg3/tg3.c': 'drivers/tg3/tg3_core.c',
    'tg3/tg3.h': 'drivers/tg3/tg3.h',
    'tg3/tg3_hw.c': 'drivers/tg3/tg3_hw.c',
    'tg3/tg3_phy.c': 'drivers/tg3/tg3_phy.c',
    'intelx.c': 'drivers/intelx/intelx_hw.c',
    'intelx.h': 'drivers/intelx/intelx_hw.h',
    'sky2.c': 'drivers/sky2/sky2_hw.c',
    'sky2.h': 'drivers/sky2/sky2_hw.h',
    'bnxt/bnxt.c': 'drivers/bnxt/bnxt_hw.c',
    'bnxt/bnxt.h': 'drivers/bnxt/bnxt_hw.h',
    'bnxt/bnxt_hsi.h': 'drivers/bnxt/bnxt_hsi.h',
    'marvell/aqc1xx.c': 'drivers/marvell/aqc1xx_hw.c',
    'marvell/aqc1xx.h': 'drivers/marvell/aqc1xx_hw.h',
    'marvell/atl_hw.c': 'drivers/marvell/atl_hw.c',
    'marvell/atl_hw.h': 'drivers/marvell/atl_hw.h',
    'marvell/atl2_hw.c': 'drivers/marvell/atl2_hw.c',
    'marvell/atl2_hw.h': 'drivers/marvell/atl2_hw.h',
    '../../include/mii.h': 'ipxe/mii_regs.h',
    '../../include/ipxe/mii.h': 'ipxe/mii.h',
    'mii.c': 'ipxe/mii.c',
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--upstream', type=Path, help='root of the pinned iPXE source tree')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2] / 'system/net'
    lock = json.loads((root / 'provenance.json').read_text())
    assert lock['revision'] == PIN
    expected = set(LOCAL_PATHS)
    assert set(lock['source_revisions'].values()) == {PIN}
    assert set(lock['upstream_sha256']) == expected
    for name, digest in lock['upstream_sha256'].items():
        assert re.fullmatch('[0-9a-f]{64}', digest), name
        if args.upstream:
            source = (args.upstream / 'src/drivers/net' / name).resolve()
            source.relative_to(args.upstream.resolve())
            assert hashlib.sha256(source.read_bytes()).hexdigest() == digest, name
        local = root / LOCAL_PATHS[name]
        text = local.read_text(encoding='latin-1')
        assert ('SPDX-License-Identifier' in text or 'FILE_LICENCE' in text), name
        assert not re.search(r'(?:static|const)\s+[^;\n]*\b(?:firmware|fw_data)\s*\[', text), name
    tg3 = (root / 'drivers/tg3/tg3_hw.c').read_text(encoding='latin-1')
    assert 'CHIPREV_ID_5701_A0' in tg3
    print('Provenance: GPL/BSD notices, pinned import hashes and tg3 firmware gate passed' +
          (' against upstream source' if args.upstream else ' (upstream bytes not downloaded by this check)'))


if __name__ == '__main__':
    main()
