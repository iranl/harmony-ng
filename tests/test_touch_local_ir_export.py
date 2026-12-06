import runpy
import unittest
from pathlib import Path


PACKER = runpy.run_path(
    str(Path(__file__).parents[1] / "build" / "build-touch-local-ir-command.py")
)
pack_pronto = PACKER["pack_pronto"]
pack_pronto_with_repeats = PACKER["pack_pronto_with_repeats"]

LG_LONG_REPEAT = (
    "0000 006D 0024 0002 0156 00AB 0016 0015 0016 0015 0016 003F "
    "0016 0015 0016 0015 0016 0015 0016 0015 0016 0015 0016 003F "
    "0016 003F 0016 0015 0016 003F 0016 003F 0016 003F 0016 003F "
    "0016 003F 0016 0015 0016 0015 0016 003F 0016 0015 0016 0015 "
    "0016 0015 0016 003F 0016 003F 0016 003F 0016 003F 0016 0015 "
    "0016 003F 0016 003F 0016 003F 0016 0015 0016 0015 0016 05FA "
    "0156 0055 0016 0E46 0156 0055 0016 0E46"
)


class TouchLocalIrExportTests(unittest.TestCase):
    def test_long_lg_repeat_falls_back_to_one_complete_repeat(self):
        frame, used_repeats = pack_pronto_with_repeats(LG_LONG_REPEAT, 3)
        self.assertEqual(used_repeats, 1)
        self.assertEqual(len(frame), 24624)

    def test_short_command_keeps_requested_repeats(self):
        frame, used_repeats = pack_pronto_with_repeats(
            "0000 006D 0001 0000 0015 0015", 3
        )
        self.assertEqual(used_repeats, 3)
        self.assertGreater(len(frame), 0)
        self.assertEqual(pack_pronto("0000 006D 0001 0000 0015 0015", 3), frame)

    def test_command_that_cannot_fit_one_repeat_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "at one repeat"):
            pack_pronto_with_repeats("0000 006D 0001 0000 FFFF 0001", 3)

    def test_zero_length_interval_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "empty interval"):
            pack_pronto_with_repeats("0000 006D 0001 0000 0000 0015", 3)


if __name__ == "__main__":
    unittest.main()
