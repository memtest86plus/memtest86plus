#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Reusable serial (RS232 and USB) discovery and capture helpers."""

import errno
import os
from pathlib import Path
import select
import sys
import termios
import time


class SerialError(Exception):
    pass


def parse_vidpid(value):
    parts = value.lower().replace('0x', '').split(':')
    if len(parts) != 2:
        raise SerialError('expected VID:PID, got %r' % value)
    try:
        vendor, product = (int(part, 16) for part in parts)
    except ValueError:
        raise SerialError('expected hexadecimal VID:PID, got %r' % value)
    if not 0 <= vendor <= 0xffff or not 0 <= product <= 0xffff:
        raise SerialError('VID:PID out of range: %r' % value)
    return vendor, product


def _read_text(path):
    try:
        return path.read_text().strip()
    except OSError:
        return None


def serial_devices(sysfs='/sys', dev='/dev'):
    tty_root = Path(sysfs) / 'class' / 'tty'
    devices = []
    if not tty_root.is_dir():
        return devices
    names = []
    for pattern in ('ttyUSB*', 'ttyACM*', 'ttyXRUSB*'):
        names.extend(sorted(tty_root.glob(pattern)))
    for tty in sorted(names):
        current = tty / 'device'
        try:
            current = current.resolve()
        except OSError:
            pass
        vendor = product = None
        description = ''
        for parent in (current, *current.parents):
            vendor = _read_text(parent / 'idVendor')
            product = _read_text(parent / 'idProduct')
            if vendor and product:
                description = _read_text(parent / 'product') or ''
                break
        if not vendor or not product:
            continue
        try:
            vendor_id = int(vendor, 16)
            product_id = int(product, 16)
        except ValueError:
            continue
        devices.append({
            'name': tty.name,
            'device': str(Path(dev) / tty.name),
            'vid': vendor_id,
            'pid': product_id,
            'vidpid': '%04x:%04x' % (vendor_id, product_id),
            'description': description,
        })
    return devices


def find_serial(device=None, vidpid=None, sysfs='/sys', dev='/dev'):
    if device is not None and vidpid is not None:
        raise SerialError('specify either --device or --vidpid, not both')
    if device is not None:
        path = Path(device)
        if not path.exists():
            raise SerialError('serial device %s does not exist' % device)
        for entry in serial_devices(sysfs, dev):
            if Path(entry['device']) == path or entry['name'] == path.name:
                return entry
        return {'name': path.name, 'device': str(path), 'vidpid': None,
                'description': ''}
    if vidpid is None:
        raise SerialError('specify --device or --vidpid')
    vendor, product = parse_vidpid(vidpid)
    matches = [entry for entry in serial_devices(sysfs, dev)
               if entry['vid'] == vendor and entry['pid'] == product]
    if not matches:
        raise SerialError('no USB serial device matches %04x:%04x' % (vendor, product))
    if len(matches) > 1:
        names = ', '.join(entry['device'] for entry in matches)
        raise SerialError('multiple USB serial devices match %04x:%04x: %s'
                          % (vendor, product, names))
    return matches[0]


def baud_constant(baud):
    value = getattr(termios, 'B%d' % baud, None)
    if value is None:
        raise SerialError('unsupported baud rate %d' % baud)
    return value


def configure_serial(fd, baud):
    attributes = termios.tcgetattr(fd)
    attributes[0] &= ~(termios.IGNBRK | termios.BRKINT | termios.PARMRK |
                       termios.ISTRIP | termios.INLCR | termios.IGNCR |
                       termios.ICRNL | termios.IXON)
    attributes[1] &= ~termios.OPOST
    attributes[2] &= ~(termios.CSIZE | termios.PARENB)
    if hasattr(termios, 'CRTSCTS'):
        attributes[2] &= ~termios.CRTSCTS
    attributes[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
    attributes[3] &= ~(termios.ECHO | termios.ECHONL | termios.ICANON |
                       termios.ISIG | termios.IEXTEN)
    attributes[4] = attributes[5] = baud_constant(baud)
    attributes[6][termios.VMIN] = 1
    attributes[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attributes)


def capture(device, output, baud=921600, duration=None, idle_timeout=None,
            append=False, tee=False, stop=None, on_data=None):
    output = Path(output)
    try:
        output.parent.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        raise SerialError('cannot create %s: %s' % (output.parent, error))
    try:
        fd = os.open(device, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    except OSError as error:
        raise SerialError('cannot open %s: %s' % (device, error))
    total = 0
    try:
        try:
            configure_serial(fd, baud)
            termios.tcflush(fd, termios.TCIFLUSH)
            os.set_blocking(fd, True)
        except (OSError, termios.error) as error:
            raise SerialError('cannot configure %s: %s' % (device, error))
        with open(output, 'ab' if append else 'wb') as handle:
            start = time.monotonic()
            last = start
            while True:
                if stop is not None and stop.is_set():
                    break
                now = time.monotonic()
                if duration is not None and now - start >= duration:
                    break
                timeout = 0.5
                if idle_timeout is not None:
                    timeout = min(timeout, max(0.0, idle_timeout - (now - last)))
                try:
                    readable, _, _ = select.select([fd], [], [], timeout)
                except InterruptedError:
                    continue
                if not readable:
                    if idle_timeout is not None and time.monotonic() - last >= idle_timeout:
                        break
                    continue
                try:
                    data = os.read(fd, 4096)
                except InterruptedError:
                    continue
                except OSError as error:
                    if error.errno == errno.EIO:
                        break
                    raise SerialError('cannot read %s: %s' % (device, error))
                if not data:
                    break
                handle.write(data)
                handle.flush()
                if tee:
                    sys.stdout.buffer.write(data)
                    sys.stdout.buffer.flush()
                if on_data is not None:
                    on_data(data)
                total += len(data)
                last = time.monotonic()
    finally:
        os.close(fd)
    return total
