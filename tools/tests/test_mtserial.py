#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only

import os
from pathlib import Path
import pty
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import mtserial


def add_usb_serial(root, name='ttyUSB0', vid=0x1a86, pid=0x7523,
                   usb='1-1', product='CH340'):
    usbdir = root / 'bus' / 'usb' / 'devices' / usb
    usbdir.mkdir(parents=True, exist_ok=True)
    (usbdir / 'idVendor').write_text('%04x\n' % vid)
    (usbdir / 'idProduct').write_text('%04x\n' % pid)
    (usbdir / 'product').write_text(product + '\n')
    interface = usbdir / (usb + ':1.0')
    interface.mkdir(exist_ok=True)
    tty = root / 'class' / 'tty' / name
    tty.mkdir(parents=True, exist_ok=True)
    os.symlink(interface, tty / 'device')
    return tty


class SerialTests(unittest.TestCase):
    def test_parse_vidpid(self):
        self.assertEqual(mtserial.parse_vidpid('1A86:7523'), (0x1a86, 0x7523))
        self.assertEqual(mtserial.parse_vidpid('0x1a86:0x7523'), (0x1a86, 0x7523))
        for value in ('1a86', 'zz:7523', '10000:1', '1a86:10000'):
            with self.subTest(value=value):
                with self.assertRaises(mtserial.SerialError):
                    mtserial.parse_vidpid(value)

    def test_list_and_find(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            add_usb_serial(root)
            (root / 'dev').mkdir()
            (root / 'dev' / 'ttyUSB0').touch()
            entries = mtserial.serial_devices(str(root), str(root / 'dev'))
            self.assertEqual(len(entries), 1)
            self.assertEqual(entries[0]['vidpid'], '1a86:7523')
            self.assertEqual(entries[0]['description'], 'CH340')
            self.assertEqual(
                mtserial.find_serial(
                    vidpid='1a86:7523', sysfs=str(root), dev=str(root / 'dev'))['device'],
                str(root / 'dev' / 'ttyUSB0'))
            self.assertEqual(
                mtserial.find_serial(
                    device=str(root / 'dev' / 'ttyUSB0'),
                    sysfs=str(root), dev=str(root / 'dev'))['description'],
                'CH340')

    def test_find_rejects_ambiguous_and_missing(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            add_usb_serial(root, 'ttyUSB0')
            add_usb_serial(root, 'ttyUSB1', usb='1-2')
            with self.assertRaises(mtserial.SerialError):
                mtserial.find_serial(
                    vidpid='1a86:7523', sysfs=str(root), dev=str(root / 'dev'))
            with self.assertRaises(mtserial.SerialError):
                mtserial.find_serial(
                    vidpid='1a86:9999', sysfs=str(root), dev=str(root / 'dev'))
            with self.assertRaises(mtserial.SerialError):
                mtserial.find_serial(
                    device=str(root / 'dev' / 'missing'),
                    sysfs=str(root), dev=str(root / 'dev'))

    def test_explicit_platform_tty(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'dev').mkdir()
            (root / 'dev' / 'ttyS0').touch()
            entry = mtserial.find_serial(
                device=str(root / 'dev' / 'ttyS0'), sysfs=str(root),
                dev=str(root / 'dev'))
            self.assertEqual(entry['name'], 'ttyS0')
            self.assertIsNone(entry['vidpid'])

    def test_baud(self):
        self.assertIsNotNone(mtserial.baud_constant(115200))
        with self.assertRaises(mtserial.SerialError):
            mtserial.baud_constant(12345)

    def test_capture_pty(self):
        master, slave = pty.openpty()
        try:
            with tempfile.TemporaryDirectory() as tmp:
                output = Path(tmp) / 'capture.bin'
                result = {}
                thread = threading.Thread(
                    target=lambda: result.setdefault(
                        'bytes', mtserial.capture(
                            os.ttyname(slave), output, baud=115200, duration=1.0)))
                thread.start()
                time.sleep(0.1)
                os.write(master, b'hello')
                thread.join(3)
                self.assertFalse(thread.is_alive())
                self.assertEqual(output.read_bytes(), b'hello')
                self.assertEqual(result['bytes'], 5)
        finally:
            os.close(master)
            os.close(slave)


if __name__ == '__main__':
    unittest.main()
