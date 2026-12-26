#!/usr/bin/env python3
"""The ramoops area of build/kernel6/ar9330_logitech_harmony-hub.dts must be RAM on 32 MB and
64 MB Hubs and clear of what runs at a warm reset (the values come from the stock U-Boot 1.1.4 of
both Hubs, read from their mtd0 dumps; see the DTS comment):

- it ends below 32 MB (a 32 MB Hub's U-Boot passes mem=32M; above it the addresses wrap onto live
  memory), at least 1 MB below U-Boot's stack top on a 32 MB Hub (31.55 MB, stack grows down);
- it starts above a serial RAM boot's image (loaded at 16 MB, at most 1.875 MB) and so above the
  kernel unpacked at 0x80060000 from at most 1.875 MB;
- the size and the record and console sizes stay as they were (128 KB, 32 KB, 64 KB).
"""

from __future__ import annotations

import pathlib
import re
import unittest

DTS = pathlib.Path(__file__).resolve().parent.parent / "build" / "kernel6" / "ar9330_logitech_harmony-hub.dts"
MB = 1 << 20
UBOOT_STACK_TOP_32 = 0x1F8BF98     # U-Boot 1.1.4 on a 32 MB Hub: reloc 0x81fdc000 - 192 KB - 80 - 128 KB - 24
RAM_BOOT_END = 0x1000000 + 0x1E0000


class RamoopsArea(unittest.TestCase):
    def test_area(self):
        text = DTS.read_text()
        m = re.search(r"ramoops@([0-9a-f]+) \{(.*?)\};", text, re.S)
        self.assertTrue(m, "no ramoops node")
        body = m.group(2)
        start, size = (int(x, 16) for x in re.search(r"reg = <0x([0-9a-f]+) 0x([0-9a-f]+)>", body).groups())
        self.assertEqual(int(m.group(1), 16), start, "unit address and reg differ")
        self.assertEqual(size, 0x20000)
        self.assertIn("record-size = <0x8000>", body)
        self.assertIn("console-size = <0x10000>", body)
        self.assertLessEqual(start + size, 32 * MB, "not RAM on a 32 MB Hub")
        self.assertLessEqual(start + size, UBOOT_STACK_TOP_32 - MB, "less than 1 MB below U-Boot's stack (32 MB Hub)")
        self.assertGreaterEqual(start, RAM_BOOT_END, "inside a serial RAM boot's image or the unpacked kernel")

    def test_bootstate_page(self):
        """U-Boot-NG's boot state (harmony_bootstate.c, U-Boot-NG board code): 4 KB no-map at
        0x1e20000, right after ramoops, under the same limits; the node points at it."""
        text = DTS.read_text()
        m = re.search(r"bootstate_mem: bootstate@([0-9a-f]+) \{(.*?)\};", text, re.S)
        self.assertTrue(m, "no bootstate reserved-memory node")
        start, size = (int(x, 16) for x in re.search(r"reg = <0x([0-9a-f]+) 0x([0-9a-f]+)>", m.group(2)).groups())
        self.assertEqual((int(m.group(1), 16), start, size), (0x1E20000, 0x1E20000, 0x1000))
        self.assertIn("no-map;", m.group(2))
        self.assertLessEqual(start + size, UBOOT_STACK_TOP_32 - MB)
        self.assertIn("memory-region = <&bootstate_mem>;", text)
        self.assertIn('compatible = "logitech,harmony-hub-bootstate";', text)

    def test_partition_nodes_match_cmdline_partitions(self):
        """Under U-Boot-NG the partitions come from mtdparts=; the kernel gives each the node with
        its label only when the node name starts with "partition-" (mtd_check_of_node): mfg's
        calibration and MAC cells depend on it."""
        text = DTS.read_text()
        self.assertNotRegex(text, r"\bpartition@", "a partition node without the partition- prefix")
        for label in ("u-boot", "kernel", "root", "data", "state", "mfg"):
            self.assertRegex(text, rf'partition-{label}@[0-9a-f]+ \{{\s*label = "{label}";')


if __name__ == "__main__":
    unittest.main()
