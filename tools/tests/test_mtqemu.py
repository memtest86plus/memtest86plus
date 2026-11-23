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


class UsbMockTests(unittest.TestCase):
    def test_normalize(self):
        self.assertEqual(
            mtqemu.normalize_usb_mock(['CH340', 'cp210x', 'ft232', 'ch9102']),
            ['ch340', 'cp2102', 'ftdi232', 'ch9102x'])
        self.assertEqual(
            mtqemu.normalize_usb_mock(['ch340', 'ch340']),
            ['ch340', 'ch340'])
        for spec in (['nope'], [''], ['ch340'] * 5):
            with self.subTest(spec=spec):
                with self.assertRaises(mtqemu.Fail):
                    mtqemu.normalize_usb_mock(spec)

    def test_argv(self):
        cfg = {'spec': {'devices': []}, 'usb_mock': ['ch340', 'cp2102']}
        self.assertEqual(mtqemu.usb_controller_argv(cfg), ['-device', 'qemu-xhci'])
        self.assertEqual(
            mtqemu.usb_mock_argv(cfg),
            ['-device', 'usb-host,vendorid=0x1a86,productid=0x7523',
             '-device', 'usb-host,vendorid=0x10c4,productid=0xea60'])
        cfg['usb_mock_hosts'] = ['hostbus=1,hostport=1']
        self.assertEqual(
            mtqemu.usb_mock_argv(cfg),
            ['-device', 'usb-host,hostbus=1,hostport=1'])
        cfg['spec']['devices'] = ['qemu-xhci']
        self.assertEqual(mtqemu.usb_controller_argv(cfg), [])

    def test_build_config(self):
        cfg = mtqemu.build_config(arch='x86_64', usb_mock=['ch341'])
        self.assertEqual(cfg['usb_mock'], ['ch340'])
        self.assertIsNone(cfg['usb_mock_hosts'])

    def test_udcs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            udc = root / 'class' / 'udc'
            (udc / 'dummy_udc.0').mkdir(parents=True)
            (udc / 'dummy_udc.0' / 'state').write_text('not attached\n')
            (udc / 'dummy_udc.1').mkdir()
            (udc / 'dummy_udc.1' / 'state').write_text('configured\n')
            (udc / 'other_udc.0').mkdir()
            self.assertEqual(mtqemu.usb_mock_udcs(str(root)), ['dummy_udc.0'])
            self.assertEqual(mtqemu.usb_mock_udcs(str(root / 'missing')), [])

    def test_find_device(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            add_usb(root, '1-1', 0x1a86, 0x7523)
            dev = root / 'bus' / 'usb' / 'devices' / '1-1'
            (dev / 'busnum').write_text('1\n')
            (dev / 'devpath').write_text('1\n')
            self.assertEqual(
                mtqemu.find_usb_mock_device(0x1a86, 0x7523, set(), str(root)),
                ('1-1', 1, '1'))
            self.assertIsNone(
                mtqemu.find_usb_mock_device(0x1a86, 0x7523, {'1-1'}, str(root)))
            self.assertIsNone(
                mtqemu.find_usb_mock_device(0x10c4, 0xea60, set(), str(root)))


if __name__ == '__main__':
    unittest.main()
