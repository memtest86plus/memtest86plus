#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only

import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import mtnet

GUEST_MAC = bytes.fromhex('020000000001')
SERVER_MAC = bytes.fromhex('020000000002')
SOURCE = bytes((192, 0, 2, 2))
DESTINATION = bytes((192, 0, 2, 1))
GATEWAY = bytes((192, 0, 2, 254))


def arp_request(sender_mac=GUEST_MAC, sender_ip=SOURCE, target_ip=DESTINATION):
    frame = (b'\xff' * 6 + sender_mac + b'\x08\x06' + mtnet.ARP_REQUEST +
             sender_mac + sender_ip + b'\0' * 6 + target_ip)
    return frame.ljust(60, b'\0')


def udp_frame(payload=b'hello', destination_mac=SERVER_MAC, source_mac=GUEST_MAC, source_ip=SOURCE,
              destination_ip=DESTINATION, source_port=6665,
              destination_port=6666):
    udp = struct.pack('!HHHH', source_port, destination_port, 8 + len(payload), 0) + payload
    pseudo = source_ip + destination_ip + bytes((0, 17)) + struct.pack('!H', len(udp))
    check = mtnet.checksum(pseudo + udp)
    udp = udp[:6] + struct.pack('!H', check) + udp[8:]
    header = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 20 + len(udp), 0,
                         0x4000, 64, 17, 0, source_ip, destination_ip)
    header = header[:10] + struct.pack('!H', mtnet.checksum(header)) + header[12:]
    frame = destination_mac + source_mac + b'\x08\x00' + header + udp
    return frame.ljust(60, b'\0')


def mtlog(*records):
    return b''.join(b'MTLOG ts=%d ev=%s\n' % (index, record)
                    for index, record in enumerate(records))


class FrameTests(unittest.TestCase):
    def test_arp_reply(self):
        reply = mtnet.arp_reply(
            arp_request(), SERVER_MAC, DESTINATION, source_ip=SOURCE, strict=True)
        self.assertEqual(reply[:6], GUEST_MAC)
        self.assertEqual(reply[6:12], SERVER_MAC)
        self.assertEqual(reply[14:22], mtnet.ARP_REPLY)
        self.assertEqual(reply[22:28], SERVER_MAC)
        self.assertEqual(reply[28:32], DESTINATION)
        self.assertEqual(reply[32:38], GUEST_MAC)
        self.assertEqual(reply[38:42], SOURCE)
        self.assertEqual(len(reply), 60)

    def test_arp_wrong_target(self):
        self.assertIsNone(mtnet.arp_reply(
            arp_request(), SERVER_MAC, GATEWAY, source_ip=SOURCE, strict=True))

    def test_udp_payload(self):
        self.assertEqual(
            mtnet.udp_payload(
                udp_frame(b'payload'), destination_mac=SERVER_MAC, source_ip=SOURCE,
                destination_ip=DESTINATION, source_port=6665,
                destination_port=6666, strict=True),
            b'payload')

    def test_udp_filters(self):
        frame = udp_frame(b'payload')
        self.assertIsNone(mtnet.udp_payload(frame, destination_port=6667))
        self.assertIsNone(mtnet.udp_payload(frame, source_port=6667))

    def test_split_frames(self):
        first = b'a' * 60
        second = b'b' * 60
        wire = struct.pack('!I', len(first)) + first + struct.pack('!I', len(second))
        frames, rest = mtnet.split_frames(b'', wire)
        self.assertEqual(frames, [first])
        self.assertEqual(rest, struct.pack('!I', len(second)))
        frames, rest = mtnet.split_frames(rest, second)
        self.assertEqual(frames, [second])
        self.assertEqual(rest, b'')

    def test_split_frames_rejects_bad_length(self):
        with self.assertRaises(mtnet.NetError):
            mtnet.split_frames(b'', struct.pack('!I', 2) + b'xx')

    def test_pcap(self):
        header = mtnet.pcap_header()
        self.assertEqual(len(header), 24)
        record = mtnet.pcap_record(b'frame', 1.5)
        self.assertEqual(struct.unpack('<IIII', record[:16]), (1, 500000, 5, 5))
        self.assertEqual(record[16:], b'frame')


class Link:
    def __init__(self):
        self.sent = []

    def sendall(self, data):
        self.sent.append(data)


class PacketServerTests(unittest.TestCase):
    def make_server(self, gateway=None):
        server = mtnet.PacketServer(
            mac=SERVER_MAC, source_ip=SOURCE,
            destination_ip=DESTINATION, gateway_ip=gateway)
        link = Link()
        server.per_link[link] = []
        server.buffers[link] = b''
        return server, link

    def test_arp_and_udp_feed(self):
        server, link = self.make_server()
        self.assertEqual(server.feed(link, struct.pack('!I', 60) + arp_request()), [])
        self.assertEqual(len(link.sent), 1)
        self.assertEqual(server.feed(link, struct.pack('!I', 60) + udp_frame(b'log')), [b'log'])
        self.assertEqual(server.payloads, [b'log'])
        self.assertEqual(server.per_link[link], [b'log'])
        self.assertEqual(len(server.packets), 2)

    def test_gateway_arp(self):
        server, link = self.make_server(gateway=GATEWAY)
        server.feed(link, struct.pack('!I', 60) + arp_request(target_ip=GATEWAY))
        self.assertEqual(len(link.sent), 1)

    def test_write_artifacts(self):
        server, link = self.make_server()
        server.feed(link, struct.pack('!I', 60) + udp_frame(b'log'))
        with tempfile.TemporaryDirectory() as tmp:
            server.write_artifacts(tmp)
            self.assertEqual((Path(tmp) / 'udp.bin').read_bytes(), b'log')
            self.assertEqual(len((Path(tmp) / 'frames.bin').read_bytes()), 64)


class LogTests(unittest.TestCase):
    def test_validate_log(self):
        data = mtlog(b'start version=1', b'test_end test=1',
                     b'done passes=1 status=pass')
        self.assertEqual(mtnet.mtlog_lines(data), data.splitlines())
        summary = mtnet.validate_log(mtnet.mtlog_lines(data))
        self.assertEqual(summary['done'], {'passes': 1, 'status': 'pass'})
        self.assertTrue(summary['test_end'])
        self.assertFalse(summary['reboot_observed'])

    def test_validate_log_requires_pass_and_test_end(self):
        with self.assertRaises(mtnet.TraceError):
            mtnet.validate_log(mtnet.mtlog_lines(mtlog(b'start version=1')))
        with self.assertRaises(mtnet.TraceError):
            mtnet.validate_log(mtnet.mtlog_lines(mtlog(
                b'done passes=1 status=fail', b'test_end test=1')))

    def test_expect_reboot(self):
        data = mtlog(b'start version=1', b'test_end test=1',
                     b'done passes=1 status=pass', b'start version=1')
        summary = mtnet.validate_log(mtnet.mtlog_lines(data), expect_reboot=True)
        self.assertTrue(summary['reboot_observed'])
        with self.assertRaises(mtnet.TraceError):
            mtnet.validate_log(mtnet.mtlog_lines(mtlog(
                b'start version=1', b'test_end test=1',
                b'done passes=1 status=pass')), expect_reboot=True)

    def test_compare_logs(self):
        network = mtlog(b'start version=1', b'test_end test=1',
                        b'done passes=1 status=pass')
        serial = b'noise\n' + network + b'trailing\n'
        summary = mtnet.compare_logs(
            mtnet.mtlog_lines(network), mtnet.mtlog_lines(serial))
        self.assertEqual(summary['network_records'], 3)
        with self.assertRaises(mtnet.TraceError):
            mtnet.compare_logs(mtnet.mtlog_lines(network),
                               mtnet.mtlog_lines(mtlog(b'start version=2')))

    def test_compare_logs_allow_net_loss(self):
        network = mtlog(b'start version=1', b'net_loss count=1',
                        b'done passes=1 status=pass')
        serial = (b'MTLOG ts=0 ev=start version=1\n'
                  b'MTLOG ts=2 ev=done passes=1 status=pass\n')
        summary = mtnet.compare_logs(mtnet.mtlog_lines(network),
                                     mtnet.mtlog_lines(serial),
                                     allow_net_loss=True)
        self.assertEqual(summary['net_loss'], 1)

    def test_console(self):
        payloads = [b'\x1b[1;1HMemtest86+'] * 3
        self.assertEqual(mtnet.console_stats(payloads)['redraws'], 3)
        summary = mtnet.check_console(payloads, min_datagrams=2,
                                      min_redraws=2, min_seconds=0)
        self.assertEqual(summary['datagrams'], 3)
        with self.assertRaises(mtnet.TraceError):
            mtnet.check_console([b'no escape'], min_datagrams=0,
                                min_redraws=0, min_seconds=0)

    def test_artifacts(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'out'
            lines = mtnet.mtlog_lines(mtlog(b'done passes=1 status=pass'))
            mtnet.write_mtlog(out / 'mtlog.log', lines)
            mtnet.write_result(out, {'status': 'pass'})
            self.assertEqual((out / 'mtlog.log').read_bytes(),
                             b'MTLOG ts=0 ev=done passes=1 status=pass\n')
            self.assertEqual(json.loads((out / 'result.json').read_text()),
                             {'status': 'pass'})


if __name__ == '__main__':
    unittest.main()
