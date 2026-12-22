#!/usr/bin/env python3
"""Compile the real cache and response path, with no daemon or network."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class StaticCacheRam(unittest.TestCase):
    def test_hub_sizes(self):
        source = Path(__file__).resolve().with_suffix(".c")
        linker = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "cache"
            subprocess.run(["cc", "-O2", "-ffunction-sections", "-fdata-sections", linker,
                            "-pthread", str(source), "-o", str(exe)], check=True)
            for reading, policy in [(None, "small"), ("bad", "small"), ("60000 MB", "small"),
                                    ("28100 kB", "small"), ("49151 kB", "small"),
                                    ("49152 kB", "large"), ("61200 kB", "large")]:
                with self.subTest(reading=reading):
                    with tempfile.TemporaryDirectory() as case_dir:
                        if reading is not None:
                            (Path(case_dir) / "meminfo").write_text(
                                f"MemFree: 5416 kB\nMemTotal:  {reading}\nMemAvailable: 10684 kB\n")
                        subprocess.run([str(exe), policy], cwd=case_dir, check=True)


if __name__ == "__main__":
    unittest.main()
