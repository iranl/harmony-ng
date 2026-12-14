"""Common checks for executables in the Linux desktop packages."""
import platform
import shutil
import subprocess

ARCHES = {"x86_64": ("amd64", 62), "aarch64": ("arm64", 183)}


def copy_file(source, path, executable=False):
    if source.is_symlink() or not source.is_file():
        raise ValueError(f"Missing or linked input: {source.name}")
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.suffix == ".desktop" and not executable:
        # A checkout staged from Windows can contain CRLF launcher entries.
        path.write_bytes(source.read_bytes().replace(b"\r\n", b"\n"))
    else:
        shutil.copyfile(source, path)
    path.chmod(0o755 if executable else 0o644)


def native(source):
    with source.open("rb") as stream:
        elf = stream.read(20)
    machine = int.from_bytes(elf[18:20], "little")
    if not elf.startswith(b"\x7fELF\x02\x01") or machine != ARCHES[platform.machine()][1]:
        raise ValueError(f"Wrong executable or architecture for {source.name}")
    result = subprocess.run(["ldd", source], capture_output=True, text=True, check=True)
    if "not found" in result.stdout:
        raise ValueError(f"Missing library for {source.name}")
