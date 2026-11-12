#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only

import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import pty
import socket
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import mtnet
import mttrace


def quiet(function):
    with contextlib.redirect_stdout(io.StringIO()):
        return function()


def free_port():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


def log_payload():
    return (b'MTLOG ts=0 ev=start version=1\n'
            b'MTLOG ts=1 ev=test_end test=1\n'
            b'MTLOG ts=2 ev=done passes=1 status=pass\n')


def send_later(port, payloads, delay=0.2):
    def run():
        time.sleep(delay)
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            for payload in payloads:
                sock.sendto(payload, ('127.0.0.1', port))
                time.sleep(0.05)
        finally:
            sock.close()
    thread = threading.Thread(target=run, daemon=True)
    thread.start()
    return thread


def network_args(output, port, **kwargs):
    values = dict(
        bind='127.0.0.1', port=port, source_ip=None, source_port=None,
        mode='log', expect_reboot=False, timeout=3.0, drain=0.1,
        console_seconds=12.0, min_datagrams=50, min_redraws=2,
        pcap=False, pcap_iface=None, output=Path(output))
    values.update(kwargs)
    return argparse.Namespace(**values)


class CheckTests(unittest.TestCase):
    def test_check_pass_and_fail(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'mtlog.log'
            path.write_bytes(log_payload())
            self.assertEqual(quiet(lambda: mttrace.check(argparse.Namespace(
                input=path, expect_reboot=False))), 0)
            path.write_bytes(b'MTLOG ts=0 ev=start version=1\n')
            self.assertEqual(quiet(lambda: mttrace.check(argparse.Namespace(
                input=path, expect_reboot=False))), mttrace.EXIT_FAIL)


def serial_args(output, device, **kwargs):
    values = dict(
        list=False, device=device, vidpid=None, baud=115200, mode='log',
        expect_reboot=False, timeout=3.0, idle_timeout=None, append=False,
        tee=False, drain=0.1, console_seconds=12.0, output=Path(output))
    values.update(kwargs)
    return argparse.Namespace(**values)


class SerialTests(unittest.TestCase):
    def test_log_capture(self):
        master, slave = pty.openpty()
        try:
            def send():
                time.sleep(0.2)
                os.write(master, log_payload())
            sender = threading.Thread(target=send, daemon=True)
            sender.start()
            with tempfile.TemporaryDirectory() as tmp:
                result = quiet(lambda: mttrace.serial(
                    serial_args(tmp, os.ttyname(slave))))
                sender.join(2)
                self.assertEqual(result, mttrace.EXIT_OK)
                data = json.loads((Path(tmp) / 'result.json').read_text())
                self.assertEqual(data['status'], 'pass')
                self.assertEqual((Path(tmp) / 'serial.log').read_bytes(),
                                 log_payload())
                self.assertEqual((Path(tmp) / 'mtlog.log').read_bytes(),
                                 log_payload())
        finally:
            os.close(master)
            os.close(slave)


class NetworkTests(unittest.TestCase):
    def test_log_capture(self):
        port = free_port()
        with tempfile.TemporaryDirectory() as tmp:
            sender = send_later(port, [log_payload()])
            result = quiet(lambda: mttrace.network(network_args(tmp, port)))
            sender.join(2)
            self.assertEqual(result, mttrace.EXIT_OK)
            data = json.loads((Path(tmp) / 'result.json').read_text())
            self.assertEqual(data['status'], 'pass')
            self.assertEqual(data['datagrams'], 1)
            self.assertEqual((Path(tmp) / 'mtlog.log').read_bytes(),
                             log_payload())

    def test_source_filter_rejects_other_sender(self):
        port = free_port()
        with tempfile.TemporaryDirectory() as tmp:
            sender = send_later(port, [log_payload()])
            result = quiet(lambda: mttrace.network(network_args(
                tmp, port, source_ip='192.0.2.99', timeout=0.8)))
            sender.join(2)
            self.assertEqual(result, mttrace.EXIT_FAIL)
            data = json.loads((Path(tmp) / 'result.json').read_text())
            self.assertEqual(data['status'], 'fail')
            self.assertEqual(data['datagrams'], 0)

    def test_console_capture(self):
        port = free_port()
        payloads = [b'\x1b[1;1HMemtest86+'] * 3
        with tempfile.TemporaryDirectory() as tmp:
            sender = send_later(port, payloads)
            result = quiet(lambda: mttrace.network(network_args(
                tmp, port, mode='console', timeout=3.0,
                console_seconds=0.2, min_datagrams=2, min_redraws=2)))
            sender.join(2)
            self.assertEqual(result, mttrace.EXIT_OK)
            data = json.loads((Path(tmp) / 'result.json').read_text())
            self.assertEqual(data['status'], 'pass')
            self.assertEqual(data['datagrams'], 3)
            self.assertEqual(data['redraws'], 3)


if __name__ == '__main__':
    unittest.main()
