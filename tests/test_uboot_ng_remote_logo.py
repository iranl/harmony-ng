"""U-Boot-NG for the screen remotes: the logo table in build/uboot_ng/patches is
build/uboot_ng/remote_logo.py's output for remote/boot-logo/harmony-ng-boot-wordmark.rgb565."""
import glob
import os
import struct
import sys
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
sys.path.insert(0, os.path.join(ROOT, 'build', 'uboot_ng'))
import remote_logo  # noqa: E402

IMAGE = os.path.join(ROOT, 'remote', 'boot-logo', 'harmony-ng-boot-wordmark.rgb565')


def patched_logo_h():
    """logo.h as the patch creates it (a new file: every line of its hunk starts with '+')."""
    patches = glob.glob(os.path.join(ROOT, 'build', 'uboot_ng', 'patches', '*.patch'))
    for path in sorted(patches):
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read().replace('\r\n', '\n')
        marker = '+++ b/board/logitech/harmony-remote/logo.h\n'
        if marker not in text:
            continue
        body = text.split(marker, 1)[1].split('\n', 1)[1]  # skip the @@ line
        lines = []
        for line in body.split('\n'):
            if not line.startswith('+'):
                break
            lines.append(line[1:])
        return '\n'.join(lines) + '\n'
    raise AssertionError('no patch creates board/logitech/harmony-remote/logo.h')


class RemoteLogo(unittest.TestCase):
    def test_patch_holds_the_generated_table(self):
        with open(IMAGE, 'rb') as f:
            expected = remote_logo.header(os.path.basename(IMAGE), f.read())
        self.assertEqual(patched_logo_h(), expected)

    def test_runs_cover_the_screen_and_round_trip(self):
        with open(IMAGE, 'rb') as f:
            data = f.read()
        pixels = []
        for count, colour in remote_logo.runs(data):
            self.assertTrue(1 <= count <= 0xFFFF)
            pixels += [colour] * count
        self.assertEqual(len(pixels), remote_logo.W * remote_logo.H)
        self.assertEqual(struct.pack(f'<{len(pixels)}H', *pixels), data)

    def test_long_runs_split_at_16_bits(self):
        data = b'\x00\x00' * (remote_logo.W * remote_logo.H)
        self.assertEqual(remote_logo.runs(data), [(0xFFFF, 0), (remote_logo.W * remote_logo.H - 0xFFFF, 0)])


if __name__ == '__main__':
    unittest.main()
