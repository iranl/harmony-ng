#!/usr/bin/env python3
"""RAM-boot a uImage on a Harmony screen remote (Elite/Ultimate/Touch) over the serial console.

Stock remote U-Boot 2010.12 ("U-Boot > " prompt, console UART2 115200 8N1) has loady, so the
image goes over YMODEM-1K into RAM (about 11 KB/s: a 3 MB image takes ~5 minutes), then
`bootm` checks the uImage CRC and boots it. Nothing is written to flash: a power cycle
or `reboot -f` boots the stock kernel again.

    python tools/uboot_loady_boot.py COM7 build/output/kernel6_remote/harmony-remote-initramfs.uImage --catch --boot
    python tools/uboot_loady_boot.py COM7 --catch --info     # read-only U-Boot facts only

--catch sends keys until the prompt appears: start the tool, then power the remote on
(bootdelay is 0, the keys must already be arriving when U-Boot checks).
"""
import argparse
import sys
import time

PROMPT = b'U-Boot > '
SOH, STX, EOT, ACK, NAK, CAN, CRC = 0x01, 0x02, 0x04, 0x06, 0x15, 0x18, ord('C')
# read-only commands for --info (no ubi part: attaching UBI can write)
INFO_COMMANDS = ['version', 'printenv', 'bdinfo', 'help', 'nand info', 'nand bad', 'mtdparts']


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
    return crc & 0xffff


def block(num, payload, size):
    payload = payload.ljust(size, b'\x1a' if num else b'\0')
    return bytes([STX if size == 1024 else SOH, num & 0xff, 0xff - (num & 0xff)]) + payload \
        + crc16(payload).to_bytes(2, 'big')


def ymodem_blocks(name, data):
    """The YMODEM-1K batch: header block 0, data blocks 1.., (EOT handled by the sender),
    then the empty block 0 that ends the batch."""
    yield block(0, name.encode() + b'\0' + str(len(data)).encode() + b'\0', 128)
    for i in range(0, len(data), 1024):
        yield block(i // 1024 + 1, data[i:i + 1024], 1024)


class Console:
    def __init__(self, port, baud, log):
        import serial  # pyserial: only when a port is opened (the tests and --help need none)
        self.ser = serial.Serial(port, baud, timeout=0.05)
        self.log = log
        self.buf = b''

    def read(self):
        data = self.ser.read(self.ser.in_waiting or 1)
        if data:
            self.buf += data
            if self.log:
                self.log.write(data)
        return data

    def send(self, data):
        self.ser.write(data.encode() if isinstance(data, str) else data)

    def wait_for(self, token, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if token in self.buf:
                before, _, self.buf = self.buf.partition(token)
                return before
            self.read()
        raise TimeoutError(f'no {token!r} within {timeout} s; last output: {self.buf[-200:]!r}')

    def wait_byte(self, wanted, timeout):
        """Next of the YMODEM control bytes in `wanted`; other bytes (echo, text) are skipped."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            while self.buf:
                b, self.buf = self.buf[0], self.buf[1:]
                if b in wanted:
                    return b
                if b == CAN:
                    raise RuntimeError('U-Boot cancelled the transfer')
            self.read()
        raise TimeoutError(f'no {[hex(w) for w in wanted]} within {timeout} s')

    def command(self, line, timeout=10):
        self.buf = b''
        self.send(line + '\r')
        return self.wait_for(PROMPT, timeout)


def send_ymodem(con, name, data, retries=10):
    blocks = list(ymodem_blocks(name, data))
    con.wait_byte({CRC}, 30)
    start = time.monotonic()
    last_report = start

    def put(blk, again=frozenset()):
        for _ in range(retries):
            con.read()
            con.buf = b''           # stale 'C'/ACK from an earlier round must not answer this block
            con.send(blk)
            try:
                if con.wait_byte({ACK, NAK} | again, 10) == ACK:
                    return
            except TimeoutError:
                pass                # U-Boot drops a bad header block silently: send it again
        raise RuntimeError(f'block {blk[1]} refused {retries} times')

    put(blocks[0], {CRC})           # a 'C' here: receiver timed out and wants the header again
    con.wait_byte({CRC}, 10)        # receiver asks for the data blocks
    for n, blk in enumerate(blocks[1:], 1):
        put(blk)
        now = time.monotonic()
        if now - last_report > 10:
            done = n * 1024
            rate = done / (now - start)
            print(f'  {done}/{len(data)} bytes, {rate / 1024:.1f} KB/s, '
                  f'{(len(data) - done) / rate:.0f} s left', flush=True)
            last_report = now
    for _ in range(retries):        # EOT until ACKed (some receivers NAK the first one)
        con.send(bytes([EOT]))
        if con.wait_byte({ACK, NAK}, 10) == ACK:
            break
    try:
        con.wait_byte({CRC}, 3)     # receiver asks for the next file: none
        put(block(0, b'', 128))
    except TimeoutError:
        pass                        # receiver ended the batch at EOT already
    print(f'Sent {len(data)} bytes in {time.monotonic() - start:.0f} s', flush=True)


def catch_prompt(con, timeout):
    print('Power the remote on now (sending keys to stop autoboot) ...', flush=True)
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        con.send(b' ')
        for _ in range(2):
            con.read()
        if PROMPT in con.buf:
            time.sleep(0.3)
            con.read()
            con.send(b'\x03')       # drop the spaces typed into the prompt line
            time.sleep(0.2)
            con.read()
            con.buf = b''
            return
    raise TimeoutError('no U-Boot prompt; is the remote powered and the port right?')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('image', nargs='?')
    ap.add_argument('--baud', type=int, default=115200)
    ap.add_argument('--addr', type=lambda s: int(s, 0), default=0xc0700000,
                    help='load address (stock bootcmd uses 0xc0700000)')
    ap.add_argument('--catch', action='store_true', help='stop autoboot first (power on after start)')
    ap.add_argument('--catch-timeout', type=float, default=120)
    ap.add_argument('--info', action='store_true', help='run read-only U-Boot commands, log them')
    ap.add_argument('--boot', action='store_true', help='bootm the image after loading')
    ap.add_argument('--watch', type=float, default=90, help='seconds of boot output to show')
    ap.add_argument('--log', default='uboot_loady_boot.log')
    args = ap.parse_args()

    data = b''
    if args.image:
        with open(args.image, 'rb') as f:
            data = f.read()
        if data[:4] != b'\x27\x05\x19\x56':
            sys.exit(f'{args.image} is not a uImage')
        # stay below 0xc1000000: DA850 U-Boot builds link at 0xc1080000 (bdinfo shows where
        # this one sits), and bootm copies the kernel down to 0xc0008000
        if not 0xc0100000 <= args.addr or args.addr + len(data) > 0xc1000000:
            sys.exit('image would not fit between 0xc0100000 and 0xc1000000')
    elif not args.info:
        sys.exit('give an image, --info, or both')

    with open(args.log, 'wb') as log:
        con = Console(args.port, args.baud, log)
        if args.catch:
            catch_prompt(con, args.catch_timeout)
        else:
            con.command('')
        if args.info:
            for c in INFO_COMMANDS:
                out = con.command(c, timeout=30)
                print(f'### {c}\n{out.decode("latin-1")}', flush=True)
        if not data:
            return
        con.buf = b''
        con.send(f'loady 0x{args.addr:08x}\r')
        send_ymodem(con, 'image.ub', data)
        out = con.wait_for(PROMPT, 10)
        print(out.decode('latin-1').strip())
        if not args.boot:
            return
        con.buf = b''
        con.send(f'bootm 0x{args.addr:08x}\r')
        end = time.monotonic() + args.watch
        while time.monotonic() < end:
            chunk = con.read()
            if chunk:
                sys.stdout.write(chunk.decode('latin-1'))
                sys.stdout.flush()


if __name__ == '__main__':
    main()
