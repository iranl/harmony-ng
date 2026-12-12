#!/usr/bin/env python3
"""Check that the kernel modules of an older root file system still load in a new kernel.

The kernels export only the symbols their own build uses (CONFIG_TRIM_UNUSED_KSYMS). After an
update that went wrong, the previous root file system runs under the new kernel: on the remote
rootfs.sqfs.old (build/kernel6_remote/init), on the Hub the root that stays when init refuses the
staged one (build/kernel6/init.c). Its modules then need every symbol they import from the kernel
image. On the remote that is the screen, the keys and the RF link.

  check_fallback_modules.py KERNEL_OUT_DIR OLD_ROOT

  KERNEL_OUT_DIR  output of build_kernel6.sh or build_kernel6_remote.sh (Module.symvers and
                  kernel6-modules.tgz or kernel6-remote-modules.tgz)
  OLD_ROOT        root file system image (.sqfs, needs unsquashfs) or a folder with the modules

Exit code 1 when an import is missing: add the name to ksyms_whitelist of that kernel, or keep the
option that provides it. Modules of another kernel version never load (as before the trimming), so
the check names those and checks the rest; with none left it exits 0 (and warns in GitHub Actions).
"""
import os
import struct
import subprocess
import sys
import tarfile
import tempfile

SHN_UNDEF = 0
SHT_SYMTAB = 2
STB_WEAK = 2


def read_module(data):
    """(imports, exports, vermagic) of a 32-bit ELF kernel module (MIPS big-endian or ARM)."""
    if data[:5] != b"\x7fELF\x01":
        raise ValueError("not a 32-bit ELF file")
    end = ">" if data[5] == 2 else "<"
    shoff, = struct.unpack_from(end + "I", data, 32)
    shentsize, shnum, shstrndx = struct.unpack_from(end + "HHH", data, 46)
    # name, type, flags, addr, offset, size, link, info, addralign, entsize
    sections = [struct.unpack_from(end + "10I", data, shoff + i * shentsize) for i in range(shnum)]

    def text(strtab, off):
        start = sections[strtab][4] + off
        return data[start:data.index(b"\0", start)].decode()

    imports, exports, vermagic = set(), set(), None
    for sec in sections:
        if sec[1] == SHT_SYMTAB:
            for off in range(sec[4], sec[4] + sec[5], 16):
                name, _value, _size, info, _other, shndx = struct.unpack_from(end + "IIIBBH", data, off)
                name = text(sec[6], name)
                if name.startswith("__ksymtab_"):
                    exports.add(name[len("__ksymtab_"):])
                elif name and shndx == SHN_UNDEF and info >> 4 != STB_WEAK:
                    imports.add(name)
        elif text(shstrndx, sec[0]) == ".modinfo":
            for item in data[sec[4]:sec[4] + sec[5]].split(b"\0"):
                if item.startswith(b"vermagic="):
                    vermagic = item[len(b"vermagic="):].decode().strip()
    return imports, exports, vermagic


def modules_in(folder):
    mods = {}
    for root, _dirs, files in os.walk(folder):
        for name in files:
            if name.endswith(".ko"):
                with open(os.path.join(root, name), "rb") as f:
                    mods[name] = read_module(f.read())
    return mods


def old_modules(path):
    if os.path.isdir(path):
        return modules_in(path)
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "root")
        subprocess.run(["unsquashfs", "-n", "-no-xattrs", "-d", out, path, "lib/modules"],
                       check=True, stdout=subprocess.DEVNULL)
        return modules_in(out)


def kernel_exports(symvers):
    """Names the kernel image itself exports. Exports of the new modules do not count: the old
    root loads its own modules, not these."""
    with open(symvers, encoding="ascii") as f:
        rows = [line.rstrip("\n").split("\t") for line in f]
    return {r[1] for r in rows if len(r) > 2 and r[2] == "vmlinux"}


def new_vermagic(out_dir):
    for name in ("kernel6-modules.tgz", "kernel6-remote-modules.tgz"):
        path = os.path.join(out_dir, name)
        if os.path.exists(path):
            with tarfile.open(path) as tar:
                for member in tar:
                    if member.name.endswith(".ko"):
                        return read_module(tar.extractfile(member).read())[2]
    raise SystemExit(f"Error: no module archive in {out_dir}")


def main(argv):
    if len(argv) != 3:
        raise SystemExit(__doc__)
    out_dir, old_root = argv[1:]
    exports = kernel_exports(os.path.join(out_dir, "Module.symvers"))
    magic = new_vermagic(out_dir)
    mods = old_modules(old_root)
    if not exports or not mods:
        raise SystemExit(f"Error: {len(exports)} kernel exports, {len(mods)} modules in {old_root}: nothing to check")
    other = {name: m for name, m in mods.items() if m[2] != magic}
    if other:
        magics = ", ".join(sorted({m[2] or "no vermagic" for m in other.values()}))
        print(f"Not checked: {len(other)} of {len(mods)} modules of {old_root} are for \"{magics}\", the new "
              f"kernel is \"{magic}\". They do not load in it: {', '.join(sorted(other))}")
        mods = {name: m for name, m in mods.items() if name not in other}
    if not mods:
        if os.environ.get("GITHUB_ACTIONS"):
            print(f"::warning::No module of {os.path.basename(old_root)} loads in the new kernel (\"{magic}\"): "
                  "after a failed update the previous root file system runs without modules")
        return 0
    own = set().union(*(m[1] for m in mods.values()))
    missing = {}
    imports = set()
    for name, (wants, _exports, _magic) in mods.items():
        imports |= wants - own
        for sym in wants - own - exports:
            missing.setdefault(sym, []).append(name)
    for sym in sorted(missing):
        print(f"Error: {sym} is not exported, {', '.join(sorted(missing[sym]))} in {old_root} uses it", file=sys.stderr)
    if missing:
        print("The previous root file system boots under this kernel when an update goes wrong, without these "
              "modules: add the names to ksyms_whitelist or keep the option that provides them", file=sys.stderr)
        return 1
    print(f"{old_root}: {len(mods)} modules, all {len(imports)} kernel symbols they import are exported")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
