#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Reusable Ethernet packet, pcap and trace validation helpers."""

import json
from pathlib import Path
import re
import socket
import struct
import time

ETH_P_ALL = 0x0003
ETH_P_IP = 0x0800
ETH_P_ARP = 0x0806
BROADCAST = b'\xff' * 6
ARP_REQUEST = b'\x00\x01\x08\x00\x06\x04\x00\x01'
ARP_REPLY = b'\x00\x01\x08\x00\x06\x04\x00\x02'
DEFAULT_NETCONSOLE_PORT = 6666
MAX_CONSOLE_DATAGRAM = 512
ANSI_ESCAPE = re.compile(rb'\x1b\[[0-9;]*[Hm]')


class NetError(Exception):
    pass


class TraceError(Exception):
    pass


def checksum(data):
    data += b'\0' * (len(data) % 2)
    total = sum(struct.unpack('!' + 'H' * (len(data) // 2), data))
    while total >> 16:
        total = (total & 65535) + (total >> 16)
    return ~total & 65535


def parse_arp_request(frame):
    if len(frame) < 42 or frame[12:14] != b'\x08\x06':
        return None
    if frame[14:22] != ARP_REQUEST:
        return None
    if frame[:6] != BROADCAST or frame[22:28] != frame[6:12]:
        return None
    return {
        'sender_mac': frame[6:12],
        'sender_ip': frame[28:32],
        'target_ip': frame[38:42],
    }


def build_arp_reply(request, mac, sender_ip):
    reply = (request['sender_mac'] + mac + b'\x08\x06' + ARP_REPLY +
             mac + sender_ip + request['sender_mac'] + request['sender_ip'])
    return reply.ljust(60, b'\0')


def arp_reply(frame, mac, neighbor, source_ip=None, strict=False):
    request = parse_arp_request(frame)
    if request is None:
        if strict:
            raise AssertionError('malformed ARP request')
        return None
    if source_ip is not None and request['sender_ip'] != source_ip:
        if strict:
            raise AssertionError('unexpected ARP sender IP')
        return None
    if request['target_ip'] != neighbor:
        return None
    return build_arp_reply(request, mac, neighbor)


def udp_payload(frame, destination_mac=None, source_ip=None, destination_ip=None,
                source_port=None, destination_port=None, strict=False,
                max_frame=2048):
    if len(frame) < 34 or frame[12:14] != b'\x08\x00':
        if strict:
            raise AssertionError('not an IPv4 frame')
        return None
    if destination_mac is not None and frame[:6] != destination_mac:
        if strict:
            raise AssertionError('unexpected destination MAC')
        return None
    ip = frame[14:34]
    if ip[0] != 0x45:
        if strict:
            raise AssertionError('not an IPv4 header')
        return None
    length = struct.unpack('!H', ip[2:4])[0]
    if length < 28 or length > max_frame or 14 + length > len(frame):
        if strict:
            raise AssertionError('bad IPv4 length')
        return None
    if source_ip is not None and ip[12:16] != source_ip:
        if strict:
            raise AssertionError('unexpected source IP')
        return None
    if destination_ip is not None and ip[16:20] != destination_ip:
        if strict:
            raise AssertionError('unexpected destination IP')
        return None
    if strict:
        if ip[8:10] != bytes((64, 17)) or ip[6:8] != b'\x40\x00':
            raise AssertionError('unexpected IPv4 header fields')
        if checksum(ip) != 0:
            raise AssertionError('bad IPv4 checksum')
        if any(frame[14 + length:]):
            raise AssertionError('nonzero Ethernet padding')
    udp = frame[34:14 + length]
    if len(udp) < 8:
        if strict:
            raise AssertionError('short UDP header')
        return None
    src, dst, size, check = struct.unpack('!HHHH', udp[:8])
    if source_port is not None and src != source_port:
        if strict:
            raise AssertionError('unexpected source port')
        return None
    if destination_port is not None and dst != destination_port:
        if strict:
            raise AssertionError('unexpected destination port')
        return None
    if size < 8 or size > len(udp):
        if strict:
            raise AssertionError('bad UDP length')
        return None
    if strict:
        if size != len(udp) or not check:
            raise AssertionError('bad UDP length or checksum')
        pseudo = ip[12:16] + ip[16:20] + bytes((0, 17)) + udp[4:6] + udp
        if checksum(pseudo) != 0:
            raise AssertionError('bad UDP checksum')
    return udp[8:size]


def split_frames(buffer, chunk, max_frame=2048):
    buffer += chunk
    frames = []
    while len(buffer) >= 4:
        length = struct.unpack('!I', buffer[:4])[0]
        if not 14 <= length <= max_frame:
            raise NetError('invalid frame length %d' % length)
        if len(buffer) < 4 + length:
            break
        frames.append(buffer[4:4 + length])
        buffer = buffer[4 + length:]
    return frames, buffer


def pcap_header():
    return struct.pack('<IHHIIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1)


def pcap_record(frame, timestamp=None):
    timestamp = time.time() if timestamp is None else timestamp
    seconds = int(timestamp)
    microseconds = int((timestamp - seconds) * 1000000)
    return struct.pack('<IIII', seconds, microseconds, len(frame), len(frame)) + frame


def mtlog_lines(data):
    if isinstance(data, str):
        data = data.encode()
    lines = []
    for line in data.splitlines():
        line = line.rstrip(b'\r')
        if line.startswith(b'MTLOG '):
            lines.append(line)
    return lines


def validate_log(lines, expect_reboot=False, require_test_end=True):
    done_index = None
    done = None
    test_end = False
    net_loss = 0
    for index, line in enumerate(lines):
        if b' ev=test_end ' in line:
            test_end = True
        if b' ev=net_loss ' in line:
            net_loss += 1
        match = re.search(rb' ev=done passes=(\d+) status=(\w+)', line)
        if match:
            done_index = index
            done = {
                'passes': int(match.group(1)),
                'status': match.group(2).decode(),
            }
    if done is None:
        raise TraceError('no final ev=done record')
    if done['status'] != 'pass':
        raise TraceError('final ev=done status is %s, expected pass' % done['status'])
    if require_test_end and not test_end:
        raise TraceError('no ev=test_end record')
    starts_after_done = 0
    if done_index is not None:
        starts_after_done = sum(
            1 for line in lines[done_index + 1:] if b' ev=start ' in line)
    reboot_observed = starts_after_done > 0
    if expect_reboot and not reboot_observed:
        raise TraceError('expected a second ev=start after ev=done')
    return {
        'records': len(lines),
        'done': done,
        'test_end': test_end,
        'reboot_observed': reboot_observed,
        'net_loss': net_loss,
    }


def compare_logs(network_lines, serial_lines, allow_net_loss=False):
    network = [line for line in network_lines if b' ev=net_loss ' not in line]
    if not network:
        raise TraceError('network trace has no MTLOG records')
    for start in range(len(serial_lines) - len(network) + 1):
        if serial_lines[start:start + len(network)] == network:
            return {
                'network_records': len(network),
                'serial_records': len(serial_lines),
                'net_loss': len(network_lines) - len(network),
            }
    if allow_net_loss:
        remaining = iter(serial_lines)
        if all(any(candidate == line for candidate in remaining) for line in network):
            return {
                'network_records': len(network),
                'serial_records': len(serial_lines),
                'net_loss': len(network_lines) - len(network),
            }
    raise TraceError('serial and network MTLOG records differ or were lost')


def console_stats(payloads):
    redraws = 0
    text = b''
    for payload in payloads:
        if not payload.startswith(b'\x1b[') or len(payload) > MAX_CONSOLE_DATAGRAM:
            raise TraceError('malformed console datagram')
        plain = ANSI_ESCAPE.sub(b'', payload)
        if b'\x1b' in plain:
            raise TraceError('incomplete ANSI escape sequence')
        if payload.startswith(b'\x1b[1;1H') and b'Memtest86+' in plain:
            redraws += 1
        text += plain
    return {'datagrams': len(payloads), 'redraws': redraws, 'text': text}


def check_console(payloads, min_datagrams=50, min_redraws=2, min_seconds=10,
                  elapsed=None):
    stats = console_stats(payloads)
    if stats['datagrams'] < min_datagrams:
        raise TraceError('only %d console datagrams, expected at least %d'
                         % (stats['datagrams'], min_datagrams))
    if stats['redraws'] < min_redraws:
        raise TraceError('only %d full redraws, expected at least %d'
                         % (stats['redraws'], min_redraws))
    if b'Memtest86+' not in stats['text']:
        raise TraceError('console output does not contain Memtest86+')
    if elapsed is not None and elapsed < min_seconds:
        raise TraceError('console capture ended after %.1fs, expected %.1fs'
                         % (elapsed, min_seconds))
    return {
        'datagrams': stats['datagrams'],
        'redraws': stats['redraws'],
    }


def write_mtlog(output, lines):
    output = Path(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(b''.join(line + b'\n' for line in lines))


def write_result(output, result):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    (output / 'result.json').write_text(json.dumps(result, indent=2) + '\n')


class PacketServer:
    def __init__(self, targets=1, mac=b'\x02\0\0\0\0\x01',
                 source_ip=bytes((192, 0, 2, 2)),
                 destination_ip=bytes((192, 0, 2, 1)),
                 gateway_ip=None, source_port=6665, destination_port=6666,
                 strict=True):
        self.targets = targets
        self.source_ip = source_ip
        self.destination_ip = destination_ip
        self.neighbor_ip = gateway_ip or destination_ip
        self.source_port = source_port
        self.destination_port = destination_port
        self.strict = strict
        self.mac = mac
        self.packets = []
        self.payloads = []
        self.per_link = {}
        self.buffers = {}
        self.listener = None
        self.links = []

    def start(self, host='127.0.0.1', timeout=15):
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind((host, 0))
        self.listener.listen(self.targets)
        self.listener.settimeout(timeout)
        return self.listener.getsockname()[1]

    def accept(self, timeout=None):
        if timeout is not None:
            self.listener.settimeout(timeout)
        link, _ = self.listener.accept()
        link.settimeout(5)
        self.links.append(link)
        self.buffers[link] = b''
        self.per_link[link] = []
        return link

    def close_listener(self):
        if self.listener is not None:
            self.listener.close()
            self.listener = None

    def feed(self, link, chunk):
        frames, self.buffers[link] = split_frames(self.buffers[link], chunk)
        received = []
        for frame in frames:
            self.packets.append(frame)
            if frame[12:14] == b'\x08\x06':
                reply = arp_reply(frame, self.mac, self.neighbor_ip,
                                  source_ip=self.source_ip, strict=self.strict)
                if reply:
                    link.sendall(struct.pack('!I', len(reply)) + reply)
            elif frame[12:14] == b'\x08\x00':
                payload = udp_payload(
                    frame, destination_mac=self.mac, source_ip=self.source_ip,
                    destination_ip=self.destination_ip,
                    source_port=self.source_port,
                    destination_port=self.destination_port,
                    strict=self.strict)
                if payload is not None:
                    self.payloads.append(payload)
                    self.per_link[link].append(payload)
                    received.append(payload)
        return received

    def close(self):
        self.close_listener()
        for link in self.links:
            try:
                link.close()
            except OSError:
                pass
        self.links = []

    def write_artifacts(self, output):
        output = Path(output)
        output.mkdir(parents=True, exist_ok=True)
        (output / 'udp.bin').write_bytes(b''.join(self.payloads))
        (output / 'frames.bin').write_bytes(
            b''.join(struct.pack('!I', len(frame)) + frame for frame in self.packets))
