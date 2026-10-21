#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import mtqemu



def add_usb(root, name, vendor, product):
    dev = root / 'bus' / 'usb' / 'devices' / name
    dev.mkdir(parents=True)
    (dev / 'idVendor').write_text('%04x\n' % vendor)
    (dev / 'idProduct').write_text('%04x\n' % product)


class UsbHostTests(unittest.TestCase):
    def test_vid_pid(self):
        entry, = mtqemu.normalize_usb_host(['1A86:7523'])
        self.assertEqual(entry['qemu'], 'vendorid=0x1a86,productid=0x7523')
        self.assertEqual(entry['selector'], {'vendorid': 0x1a86, 'productid': 0x7523})

    def test_bus_port(self):
        entry, = mtqemu.normalize_usb_host(['3.2.1'])
        self.assertEqual(entry['qemu'], 'hostbus=3,hostport=2.1')
        self.assertEqual(entry['selector'], {'hostbus': 3, 'hostport': '2.1'})

    def test_property_list(self):
        entry, = mtqemu.normalize_usb_host(
            ['vendorid=0x1a86,productid=0x7523,guest-reset=off'])
        self.assertEqual(
            entry['qemu'], 'vendorid=0x1a86,productid=0x7523,guest-reset=off')
        self.assertEqual(entry['selector'], {'vendorid': 0x1a86, 'productid': 0x7523})

    def test_rejects_bad_properties(self):
        for spec in (
            'guest-reset=off',
            'vendorid=0x1a86,id=usb0',
            'hostport=2.1',
            'hostbus=3',
            'vendorid=0x1a86,vendorid=0x1a86',
            '',
        ):
            with self.subTest(spec=spec):
                with self.assertRaises(mtqemu.Fail):
                    mtqemu.normalize_usb_host([spec])

    def test_warnings(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            add_usb(root, '3-2.1', 0x1a86, 0x7523)
            add_usb(root, '3-2.2', 0x1a86, 0x7523)
            port, = mtqemu.normalize_usb_host(['3.2.1'])
            missing, = mtqemu.normalize_usb_host(['3.2.3'])
            vidpid, = mtqemu.normalize_usb_host(['1a86:7523'])
            missing_id, = mtqemu.normalize_usb_host(['1a86:9999'])
            self.assertEqual(mtqemu.usb_host_warnings([port], str(root)), [])
            self.assertTrue(mtqemu.usb_host_warnings([missing], str(root)))
            self.assertTrue(mtqemu.usb_host_warnings([vidpid], str(root)))
            self.assertTrue(mtqemu.usb_host_warnings([missing_id], str(root)))

    def test_argv(self):
        entry, = mtqemu.normalize_usb_host(['1a86:7523'])
        cfg = {'spec': {'devices': []}, 'usb_msd': [], 'usb_host': [entry]}
        self.assertEqual(mtqemu.usb_controller_argv(cfg), ['-device', 'qemu-xhci'])
        self.assertEqual(
            mtqemu.usb_host_argv(cfg),
            ['-device', 'usb-host,vendorid=0x1a86,productid=0x7523'])
        cfg['spec']['devices'] = ['qemu-xhci']
        self.assertEqual(mtqemu.usb_controller_argv(cfg), [])


if __name__ == '__main__':
    unittest.main()
