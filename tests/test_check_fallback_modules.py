"""Host test for build/check_fallback_modules.py: small hand-made ELF modules in both byte orders."""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import struct
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "build"))
import check_fallback_modules as cfm  # noqa: E402

MAGIC = "6.18.65-harmony mod_unload MIPS32_R2 32BIT "


def module(end: str, imports=(), exports=(), weak=(), magic=MAGIC) -> bytes:
    """A 32-bit ELF file with .modinfo, .symtab and .strtab, as far as the check reads it."""
    strtab, syms = b"\0", struct.pack(end + "IIIBBH", 0, 0, 0, 0, 0, 0)
    for names, info, shndx in ((imports, 0x10, 0), (weak, 0x20, 0), (["__ksymtab_" + e for e in exports], 0, 1),
                               (["init_module"], 0x12, 1)):
        for name in names:
            syms += struct.pack(end + "IIIBBH", len(strtab), 0, 0, info, 0, shndx)
            strtab += name.encode() + b"\0"
    shstr = b"\0.modinfo\0.symtab\0.strtab\0"
    body, offsets = b"", []
    for data in (b"license=GPL\0vermagic=" + magic.encode() + b"\0", syms, strtab, shstr):
        offsets.append((52 + len(body), len(data)))
        body += data
    sections = [(0,) * 10]
    for name, kind, link, (off, size) in ((1, 1, 0, offsets[0]), (10, 2, 3, offsets[1]),
                                          (18, 3, 0, offsets[2]), (18, 3, 0, offsets[3])):
        sections.append((name, kind, 0, 0, off, size, link, 0, 1, 16))
    head = b"\x7fELF\x01" + (b"\x02" if end == ">" else b"\x01") + b"\x01" + bytes(9)
    head += struct.pack(end + "HHIIIIIHHHHHH", 1, 8, 1, 0, 0, 52 + len(body), 0, 52, 0, 0, 40, 5, 4)
    return head + body + b"".join(struct.pack(end + "10I", *s) for s in sections)


class CheckFallbackModules(unittest.TestCase):
    def run_check(self, old: dict[str, bytes], symvers: str, end: str = ">",
                  archive: str = "kernel6-modules.tgz") -> tuple[int, str]:
        with tempfile.TemporaryDirectory() as tmp:
            out, root = pathlib.Path(tmp, "out"), pathlib.Path(tmp, "old", "lib", "modules", "x")
            out.mkdir()
            root.mkdir(parents=True)
            (out / "Module.symvers").write_text(symvers)
            new = module(end, ["printk"])
            with tarfile.open(out / archive, "w:gz") as tar:
                info = tarfile.TarInfo("6.18.65-harmony/new.ko")
                info.size = len(new)
                tar.addfile(info, io.BytesIO(new))
            for name, data in old.items():
                (root / name).write_bytes(data)
            text = io.StringIO()
            with contextlib.redirect_stdout(text), contextlib.redirect_stderr(text):
                rc = cfm.main(["check", str(out), str(pathlib.Path(tmp, "old"))])
            return rc, text.getvalue()

    def test_all_exported(self):
        for end in "><":
            with self.subTest(end=end):
                rc, text = self.run_check({"a.ko": module(end, ["printk"], weak=["maybe"])},
                                          "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n", end)
                self.assertEqual(rc, 0, text)
                self.assertIn("1 modules, all 1 kernel symbols", text)

    def test_missing_export_fails(self):
        rc, text = self.run_check({"a.ko": module(">", ["printk", "spi_sync_locked"])},
                                  "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n")
        self.assertEqual(rc, 1)
        self.assertIn("spi_sync_locked is not exported, a.ko", text)
        self.assertNotIn("printk is not", text)

    def test_symbols_of_the_old_modules(self):
        # the old root loads its own library module: its exports count, those of the new build's do not
        symvers = "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n0x0\tlib_fn\tdrivers/lib\tEXPORT_SYMBOL\t\n"
        user = module(">", ["lib_fn"])
        rc, text = self.run_check({"user.ko": user, "lib.ko": module(">", ["printk"], ["lib_fn"])}, symvers)
        self.assertEqual(rc, 0, text)
        rc, text = self.run_check({"user.ko": user}, symvers)
        self.assertEqual(rc, 1, text)

    def test_remote_archive(self):
        rc, text = self.run_check({"a.ko": module("<", ["printk"])}, "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n",
                                  "<", "kernel6-remote-modules.tgz")
        self.assertEqual(rc, 0, text)
        self.assertIn("1 modules, all 1 kernel symbols", text)

    def test_other_kernel_version(self):
        old = {"a.ko": module(">", ["gone"], magic="6.18.60-harmony mod_unload ")}
        for actions in ("", "true"):
            with self.subTest(actions=actions), mock.patch.dict(os.environ, GITHUB_ACTIONS=actions):
                rc, text = self.run_check(old, "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n")
                self.assertEqual(rc, 0)
                self.assertIn("Not checked: 1 of 1 modules", text)
                warnings = [line for line in text.splitlines() if line.startswith("::warning::")]
                self.assertEqual(len(warnings), 1 if actions else 0, text)
                if warnings:
                    self.assertRegex(warnings[0], r"No module of \S+/old loads", "the path names the release")

    def test_mixed_kernel_versions(self):
        # a module of another build is named, the others are still checked
        extra = module(">", ["gone"], magic="6.18.60-harmony mod_unload ")
        symvers = "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n"
        rc, text = self.run_check({"a.ko": module(">", ["spi_sync_locked"]), "extra.ko": extra}, symvers)
        self.assertEqual(rc, 1, text)
        self.assertIn("Not checked: 1 of 2 modules", text)
        self.assertIn("They do not load in it: extra.ko", text)
        self.assertIn("spi_sync_locked is not exported, a.ko", text)
        self.assertNotIn("gone", text)
        rc, text = self.run_check({"a.ko": module(">", ["printk"]), "extra.ko": extra}, symvers)
        self.assertEqual(rc, 0, text)
        self.assertIn("1 modules, all 1 kernel symbols", text)
        self.assertNotIn("::warning::", text)
        # a module that does not load exports nothing to the others
        helper = module(">", ["printk"], ["helper"], magic="6.18.60-harmony mod_unload ")
        rc, text = self.run_check({"b.ko": module(">", ["helper"]), "other.ko": helper}, symvers)
        self.assertEqual(rc, 1, text)
        self.assertIn("helper is not exported, b.ko", text)
        # the kernel refuses a module without a vermagic
        rc, text = self.run_check({"a.ko": module(">", ["printk"]), "none.ko": module(">", ["gone"], magic="")}, symvers)
        self.assertEqual(rc, 0, text)
        self.assertIn("\"no vermagic\"", text)
        self.assertIn("They do not load in it: none.ko", text)

    def test_nothing_to_check_is_an_error(self):
        with self.assertRaises(SystemExit):
            self.run_check({}, "0x0\tprintk\tvmlinux\tEXPORT_SYMBOL\t\n")
        with self.assertRaises(SystemExit):
            self.run_check({"a.ko": module(">", ["printk"])}, "")


if __name__ == "__main__":
    unittest.main()
