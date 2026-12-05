"""tools/uboot_loady_boot.py YMODEM-1K sender against a fake U-Boot loady receiver."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
import uboot_loady_boot as m  # noqa: E402


class FakeLoady(m.Console):
    """Receiver like U-Boot's xyzModem: 'C' to start, ACK per good block, NAK for one bad CRC."""

    def __init__(self, nak_block=None, drop_header=False):
        self.log = None
        self.buf = b'CC'
        self.files = []
        self.data = b''
        self.nak_block = nak_block
        self.pending = b''
        self.drop_header = drop_header

    def read(self):
        return b''

    def send(self, data):
        self.pending += data
        while self.pending:
            b = self.pending[0]
            if b == m.EOT:
                self.pending = self.pending[1:]
                self.buf += bytes([m.ACK, m.CRC])
                continue
            size = 1024 if b == m.STX else 128
            if len(self.pending) < size + 5:
                return
            blk, self.pending = self.pending[:size + 5], self.pending[size + 5:]
            num, payload = blk[1], blk[3:3 + size]
            assert blk[2] == 0xff - num
            if num == self.nak_block:
                self.nak_block = None
                self.buf += bytes([m.NAK])
                continue
            assert int.from_bytes(blk[-2:], 'big') == m.crc16(payload)
            if num == 0 and self.drop_header:
                self.drop_header = False
                self.buf += bytes([m.CRC])     # bad header: silent, then 'C' after its timeout
                continue
            if num == 0:
                name, size_text = payload.split(b'\0')[:2]
                self.files.append((name, int(size_text) if size_text else None))
                self.buf += bytes([m.ACK, m.CRC] if name else [m.ACK])
            else:
                self.data += payload
                self.buf += bytes([m.ACK])


class YmodemTest(unittest.TestCase):
    def test_crc16_xmodem(self):
        self.assertEqual(m.crc16(b'123456789'), 0x31C3)

    def test_transfer_with_retry(self):
        data = bytes(range(256)) * 13 + b'tail'
        rx = FakeLoady(nak_block=2)
        m.send_ymodem(rx, 'image.ub', data)
        self.assertEqual(rx.files, [(b'image.ub', len(data)), (b'', None)])
        self.assertEqual(rx.data[:len(data)], data)
        self.assertEqual(set(rx.data[len(data):]), {0x1a})

    def test_header_resent_after_receiver_timeout(self):
        rx = FakeLoady(drop_header=True)
        m.send_ymodem(rx, 'image.ub', b'x' * 2000)
        self.assertEqual(rx.files, [(b'image.ub', 2000), (b'', None)])
        self.assertEqual(rx.data[:2000], b'x' * 2000)


if __name__ == '__main__':
    unittest.main()
