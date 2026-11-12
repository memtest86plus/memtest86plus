#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Capture and validate physical-machine network or serial traces."""

import argparse
import json
from pathlib import Path
import socket
import sys
import threading
import time

import mtnet
import mtserial

EXIT_OK = 0
EXIT_USAGE = 1
EXIT_NO_DATA = 2
EXIT_FAIL = 3


class PcapCapture:
    def __init__(self, iface):
        self.iface = iface
        self.sock = None
        self.frames = []
        self.stop = threading.Event()
        self.thread = None

    def start(self):
        if not hasattr(socket, 'AF_PACKET'):
            raise mtnet.TraceError('--pcap requires Linux AF_PACKET support')
        try:
            self.sock = socket.socket(socket.AF_PACKET, socket.SOCK_RAW,
                                      socket.htons(mtnet.ETH_P_ALL))
            self.sock.bind((self.iface, 0))
            self.sock.settimeout(0.5)
        except OSError as error:
            raise mtnet.TraceError('cannot capture %s: %s' % (self.iface, error))
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.stop.is_set():
            try:
                frame = self.sock.recv(65535)
            except socket.timeout:
                continue
            except OSError:
                return
            self.frames.append((time.time(), frame))

    def finish(self, output):
        self.stop.set()
        if self.thread is not None:
            self.thread.join(timeout=2)
        if self.sock is not None:
            self.sock.close()
            self.sock = None
        path = Path(output) / 'capture.pcap'
        with open(path, 'wb') as handle:
            handle.write(mtnet.pcap_header())
            for timestamp, frame in self.frames:
                handle.write(mtnet.pcap_record(frame, timestamp))
        return len(self.frames)


def _write_network_artifacts(output, payloads, records):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    (output / 'udp.bin').write_bytes(b''.join(payloads))
    mtnet.write_mtlog(output / 'mtlog.log', records)


def _network_failure(output, args, error, payloads, records):
    result = {
        'source': 'network',
        'mode': args.mode,
        'bind': args.bind,
        'port': args.port,
        'datagrams': len(payloads),
        'bytes': sum(len(payload) for payload in payloads),
        'mtlog_records': len(records),
        'status': 'fail',
        'error': str(error),
    }
    mtnet.write_result(output, result)
    print(json.dumps(result))
    return EXIT_FAIL


def network(args):
    if args.pcap and not args.pcap_iface:
        raise SystemExit('--pcap requires --pcap-iface')
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        sock.bind((args.bind, args.port))
    except OSError as error:
        sock.close()
        raise mtnet.TraceError('cannot bind %s:%d: %s'
                               % (args.bind, args.port, error))
    sock.settimeout(0.5)
    pcap = PcapCapture(args.pcap_iface) if args.pcap else None
    payloads = []
    records = []
    frames = 0
    first = None
    starts = 0
    drain_deadline = None
    deadline = time.monotonic() + args.timeout
    try:
        if pcap is not None:
            pcap.start()
        while time.monotonic() < deadline:
            try:
                payload, address = sock.recvfrom(65535)
            except socket.timeout:
                continue
            if args.source_ip is not None and address[0] != args.source_ip:
                continue
            if args.source_port is not None and address[1] != args.source_port:
                continue
            if first is None:
                first = time.monotonic()
            payloads.append(payload)
            lines = mtnet.mtlog_lines(payload)
            records.extend(lines)
            if args.mode == 'log':
                starts += sum(1 for line in lines if b' ev=start ' in line)
                done = any(b' ev=done ' in line for line in lines)
                test_end = any(b' ev=test_end ' in line for line in lines)
                if done and test_end:
                    if not args.expect_reboot or starts >= 2:
                        if drain_deadline is None:
                            drain_deadline = time.monotonic() + args.drain
                if drain_deadline is not None and time.monotonic() >= drain_deadline:
                    break
            elif first is not None and time.monotonic() - first >= args.console_seconds:
                break
    finally:
        sock.close()
        if pcap is not None and pcap.thread is not None:
            frames = pcap.finish(output)
    _write_network_artifacts(output, payloads, records)
    elapsed = (time.monotonic() - first) if first is not None else 0.0
    if not payloads:
        return _network_failure(output, args, 'no UDP datagrams received',
                                payloads, records)
    try:
        if args.mode == 'log':
            summary = mtnet.validate_log(records, expect_reboot=args.expect_reboot)
            summary.update({
                'datagrams': len(payloads),
                'bytes': sum(len(payload) for payload in payloads),
                'pcap_frames': frames,
            })
        else:
            summary = mtnet.check_console(
                payloads, min_datagrams=args.min_datagrams,
                min_redraws=args.min_redraws,
                min_seconds=args.console_seconds, elapsed=elapsed)
            summary.update({
                'bytes': sum(len(payload) for payload in payloads),
                'pcap_frames': frames,
            })
    except mtnet.TraceError as error:
        return _network_failure(output, args, error, payloads, records)
    result = {
        'source': 'network',
        'mode': args.mode,
        'bind': args.bind,
        'port': args.port,
        'status': 'pass',
        'pcap': bool(args.pcap),
    }
    result.update(summary)
    mtnet.write_result(output, result)
    print(json.dumps(result))
    return EXIT_OK


def _serial_failure(output, args, error, data, records):
    result = {
        'source': 'serial',
        'mode': args.mode,
        'device': args.device or args.vidpid,
        'baud': args.baud,
        'bytes': len(data),
        'mtlog_records': len(records),
        'status': 'fail',
        'error': str(error),
    }
    mtnet.write_result(output, result)
    print(json.dumps(result))
    return EXIT_FAIL


def serial(args):
    if args.list:
        for entry in mtserial.serial_devices():
            print('%s\t%s\t%s' % (entry['device'], entry['vidpid'],
                                  entry['description']))
        return EXIT_OK
    if args.output is None:
        raise SystemExit('serial capture requires --output')
    if args.device is None and args.vidpid is None:
        raise SystemExit('serial capture requires --device or --vidpid')
    entry = mtserial.find_serial(args.device, args.vidpid)
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)
    path = output / 'serial.log'
    state = {
        'first': None,
        'starts': 0,
        'drain': None,
    }
    stop = threading.Event()

    def on_data(data):
        lines = mtnet.mtlog_lines(data)
        if args.mode == 'log':
            state['starts'] += sum(1 for line in lines if b' ev=start ' in line)
            done = any(b' ev=done ' in line for line in lines)
            test_end = any(b' ev=test_end ' in line for line in lines)
            if done and test_end:
                if not args.expect_reboot or state['starts'] >= 2:
                    if state['drain'] is None:
                        state['drain'] = time.monotonic() + args.drain
        elif state['first'] is None:
            state['first'] = time.monotonic()

    def run_capture():
        try:
            mtserial.capture(entry['device'], path, baud=args.baud,
                             duration=args.timeout, idle_timeout=args.idle_timeout,
                             append=args.append, tee=args.tee,
                             stop=stop, on_data=on_data)
        except mtserial.SerialError as error:
            state['error'] = error
            stop.set()

    thread = threading.Thread(target=run_capture, daemon=True)
    thread.start()
    deadline = time.monotonic() + args.timeout
    try:
        while thread.is_alive() and time.monotonic() < deadline:
            if args.mode == 'log':
                if state['drain'] is not None and time.monotonic() >= state['drain']:
                    stop.set()
            elif state['first'] is not None:
                if time.monotonic() - state['first'] >= args.console_seconds:
                    stop.set()
            time.sleep(0.1)
    finally:
        stop.set()
        thread.join(timeout=2)
    if 'error' in state:
        raise state['error']
    data = path.read_bytes() if path.exists() else b''
    records = mtnet.mtlog_lines(data)
    if not data:
        return _serial_failure(output, args, 'no serial data received', data, records)
    mtnet.write_mtlog(output / 'mtlog.log', records)
    try:
        if args.mode == 'log':
            summary = mtnet.validate_log(records, expect_reboot=args.expect_reboot)
        else:
            if b'Memtest86+' not in data:
                raise mtnet.TraceError('serial console output does not contain Memtest86+')
            summary = {'bytes': len(data)}
    except mtnet.TraceError as error:
        return _serial_failure(output, args, error, data, records)
    result = {
        'source': 'serial',
        'mode': args.mode,
        'device': entry['device'],
        'vidpid': entry.get('vidpid'),
        'baud': args.baud,
        'status': 'pass',
        'bytes': len(data),
    }
    result.update(summary)
    mtnet.write_result(output, result)
    print(json.dumps(result))
    return EXIT_OK


def check(args):
    data = Path(args.input).read_bytes()
    records = mtnet.mtlog_lines(data)
    try:
        summary = mtnet.validate_log(records, expect_reboot=args.expect_reboot)
    except mtnet.TraceError as error:
        result = {'input': str(args.input), 'status': 'fail', 'error': str(error)}
        print(json.dumps(result))
        return EXIT_FAIL
    result = {'input': str(args.input), 'status': 'pass'}
    result.update(summary)
    print(json.dumps(result))
    return EXIT_OK


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest='command', required=True)

    net = subparsers.add_parser('network', help='capture UDP netconsole traces')
    net.add_argument('--bind', default='0.0.0.0',
                     help='local IPv4 address to bind (default 0.0.0.0)')
    net.add_argument('--port', type=int, default=mtnet.DEFAULT_NETCONSOLE_PORT,
                     help='destination UDP port (default %d)'
                          % mtnet.DEFAULT_NETCONSOLE_PORT)
    net.add_argument('--source-ip', help='only accept this sender IPv4 address')
    net.add_argument('--source-port', type=int, help='only accept this sender port')
    net.add_argument('--mode', choices=('log', 'console'), default='log')
    net.add_argument('--expect-reboot', action='store_true',
                     help='require a second ev=start after ev=done')
    net.add_argument('--timeout', type=float, default=900,
                     help='overall timeout in seconds (default 900)')
    net.add_argument('--drain', type=float, default=1.0,
                     help='seconds to keep reading after completion (default 1.0)')
    net.add_argument('--console-seconds', type=float, default=12,
                     help='console capture seconds after first datagram (default 12)')
    net.add_argument('--min-datagrams', type=int, default=50)
    net.add_argument('--min-redraws', type=int, default=2)
    net.add_argument('--pcap', action='store_true',
                     help='also write a passive raw packet capture')
    net.add_argument('--pcap-iface', help='interface for --pcap')
    net.add_argument('--output', type=Path, required=True,
                     help='artifact directory')

    ser = subparsers.add_parser('serial', help='capture an RS232 or USB serial trace')
    ser.add_argument('--list', action='store_true', help='list USB serial devices')
    ser.add_argument('--device', help='serial device path (for example /dev/ttyUSB0)')
    ser.add_argument('--vidpid', help='USB VID:PID (for example 1a86:7523)')
    ser.add_argument('--baud', type=int, default=115200,
                     help='baud rate (default 115200)')
    ser.add_argument('--mode', choices=('log', 'console'), default='log')
    ser.add_argument('--expect-reboot', action='store_true',
                     help='require a second ev=start after ev=done')
    ser.add_argument('--timeout', type=float, default=900,
                     help='overall timeout in seconds (default 900)')
    ser.add_argument('--idle-timeout', type=float, default=None,
                     help='stop after this many idle seconds')
    ser.add_argument('--append', action='store_true',
                     help='append to an existing serial.log')
    ser.add_argument('--tee', action='store_true',
                     help='also write captured bytes to stdout')
    ser.add_argument('--drain', type=float, default=1.0,
                     help='seconds to keep reading after completion (default 1.0)')
    ser.add_argument('--console-seconds', type=float, default=12,
                     help='console capture seconds after first data (default 12)')
    ser.add_argument('--output', type=Path, help='artifact directory')

    chk = subparsers.add_parser('check', help='validate a saved MTLOG capture')
    chk.add_argument('--input', type=Path, required=True)
    chk.add_argument('--expect-reboot', action='store_true')

    args = parser.parse_args(argv)
    try:
        if args.command == 'network':
            return network(args)
        if args.command == 'serial':
            return serial(args)
        if args.command == 'check':
            return check(args)
    except (mtnet.TraceError, mtserial.SerialError) as error:
        print('mttrace: %s' % error, file=sys.stderr)
        return EXIT_FAIL
    except OSError as error:
        print('mttrace: %s' % error, file=sys.stderr)
        return EXIT_NO_DATA
    return EXIT_USAGE


if __name__ == '__main__':
    sys.exit(main())
