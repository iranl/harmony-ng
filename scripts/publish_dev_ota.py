#!/usr/bin/env python3
"""publish_dev_ota.py - sign and publish one development build (docs/DEV_BUILDS.md).

Runs in the signing job of .github/workflows/dev-ota.yml, from main's checkout, with the
development key (OTA_DEV_SIGNING_KEY, Environment ota-dev). The build job's artifact is untrusted
data: it is read from a directory outside the checkout and nothing in it is run or imported.

  1. The key: its public half must be in main's OTA_DEV_PUBKEYS and not a release key.
  2. Only the allow-listed files are taken (regular files, size capped): hub_ota.tar.gz,
     bin/arm/remote_ui.ota.gz (and bin/arm/remote_ui-shared.ota.gz when built), the two Linux 6.18 images and platform (the platform the binaries
     were built for: a name from PLATFORMS, exactly, or the build is refused). Everything else in the artifact is
     ignored; the manifest is built new here from hashes computed here, never edited from one the
     build wrote.
  3. The version must be inside the binaries (hub_daemon in hub_ota.tar.gz, remote_ui in the
     remote image, and the package's VERSION): a build whose version edit did not reach them
     would install, report another version and be offered again for ever. The archives are read,
     never extracted.
  4. Versions only grow: a version not greater than every published one is refused, except the
     same version of the same commit (a re-run).
  5. The folder (nightly, pr/<N>, branch/<folder>) gets VERSION, release.json, build.json, the
     files, manifest.json (version, ota_installable, platform, dev{channel, kind, pr, branch, sha,
     run, built_at}, files) and manifest.json.sig.
  6. Retention (decision D11): the nightly and the 10 newest pull request and branch builds; a
     build of a closed pull request or of a deleted branch goes; 32 MB per build, 250 MB in all
     (the oldest pull request and branch builds go first; a build that cannot fit is refused).
  7. index.json (unsigned: the build list of GET /api/update-dev-builds, which checks every field),
     then one squashed commit force-pushed to ota-dev (only that branch).

In the workflow, the published platform is also written to $GITHUB_OUTPUT (platform=<name>, a
value from PLATFORMS only): the comment job tells testers which Hubs can install the build.

--output DIR writes the tree to DIR instead of pushing (tests, a dry run); --current DIR reads the
published tree from DIR instead of fetching ota-dev.

--sweep-only: step 6 without a new build (the workflow runs it when the nightly is skipped because
main did not move, so a closed pull request's build does not stay installable on a quiet main):
needs both listings, signs nothing, pushes only when a folder goes.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "scripts"))
import dev_ota_plan  # noqa: E402  (main's copy: the folder rule and the key parser)

PLATFORM = "v4"   # a build without a platform file (main's build/ci_build_all.sh before #367)
# the platforms a build may name (payload/source/ota_source.h HARMONY_OTA_PLATFORM): v4 is
# uClibc-ng 1.0.24, v4-time64 uClibc-ng 1.0.59 with 64-bit time_t (#367). A Hub takes a build only
# for its own platform (ota_verify.c) and lists only those (http_api_ota.c dev_build_entry).
PLATFORMS = ("v4", "v4-time64")
BRANCH = "ota-dev"
# name in the artifact and in the folder -> required
ALLOWED = {
    # what the binaries were built for (build/output/platform, written by build/compile_all.sh
    # from #367 on); a build without it is v4
    "platform": False,
    "hub_ota.tar.gz": True,
    "bin/arm/remote_ui.ota.gz": True,
    # the shared-library remote image (rf_ota.h RF_OTA_SHARED_IMAGE): v4-time64 builds only
    "bin/arm/remote_ui-shared.ota.gz": False,
    "kernel6/harmony-hub-flash.uImage": True,
    # the kernel of a system on a USB stick (docs/USB_BOOT.md): optional, a build from before it has none
    "kernel6/harmony-hub-usb.uImage": False,
    "kernel6/harmony-hub-rootfs.sqfs": True,
    # the kernel module packages of that system (docs/KERNEL_PACKAGES.md, build/kernel6/packages.list):
    # optional, a build from before them has none
    "kernel6/pkg/usb-storage.tar.gz": False,
    "kernel6/pkg/usb-wifi.tar.gz": False,
    # the kernel build they fit (update.sh finds the release of the running system by it)
    "kernel6/kbuild-id": False,
}
MAX_BUILD_BYTES = 32 * 1024 * 1024
MAX_TOTAL_BYTES = 250 * 1024 * 1024
MAX_KEPT_BUILDS = 10  # pull request and branch builds; the nightly comes on top
MAX_MEMBER_BYTES = 24 * 1024 * 1024


class PublishError(Exception):
    pass


def file_hashes(path: Path) -> tuple[str, str]:
    md5, sha = hashlib.md5(), hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            md5.update(chunk)
            sha.update(chunk)
    return md5.hexdigest(), sha.hexdigest()


def release_pubkeys(keys_text: str) -> list[str]:
    m = re.search(r"#define\s+OTA_RELEASE_PUBKEYS((?:\\\n|[^\n])*)", keys_text)
    if not m:
        return []
    body = m.group(1).replace("\\\n", " ")
    out = []
    for block in re.findall(r"\{([^}]*)\}", body):
        b = re.findall(r"0x([0-9a-fA-F]{2})", block)
        if len(b) == 32:
            out.append("".join(b).lower())
    return out


def build_signer(work: Path) -> Path:
    tool = work / "ota_sign"
    src = REPO_ROOT / "payload" / "source"
    subprocess.run([os.environ.get("CC_HOST", "cc"), "-O2", f"-I{src}", "-o", str(tool),
                    str(REPO_ROOT / "tools" / "ota_sign.c"), str(src / "tweetnacl.c")], check=True)
    return tool


def check_key(signer: Path, keys_text: str) -> None:
    if not os.environ.get("OTA_DEV_SIGNING_KEY", "").strip():
        raise PublishError("OTA_DEV_SIGNING_KEY is not set: nothing is published unsigned")
    env = dict(os.environ, OTA_SIGNING_KEY=os.environ["OTA_DEV_SIGNING_KEY"])
    r = subprocess.run([str(signer), "pubkey"], capture_output=True, text=True, env=env)
    pub = r.stdout.strip().lower()
    if r.returncode != 0 or not re.fullmatch(r"[0-9a-f]{64}", pub):
        raise PublishError("OTA_DEV_SIGNING_KEY is not a key (64 hex characters)")
    if pub in release_pubkeys(keys_text):
        raise PublishError("OTA_DEV_SIGNING_KEY is a release key: refused (every Hub would accept its builds)")
    if pub not in dev_ota_plan.dev_pubkeys(keys_text):
        raise PublishError("the public half of OTA_DEV_SIGNING_KEY is not in main's OTA_DEV_PUBKEYS")


def sign(signer: Path, manifest: Path) -> str:
    env = dict(os.environ, OTA_SIGNING_KEY=os.environ["OTA_DEV_SIGNING_KEY"])
    r = subprocess.run([str(signer), "sign", str(manifest)], capture_output=True, text=True, env=env)
    sig = r.stdout.strip()
    if r.returncode != 0 or not re.fullmatch(r"[0-9a-f]{128}", sig):
        raise PublishError(f"signing failed: {r.stderr.strip()}")
    return sig


def take_files(artifact: Path) -> dict[str, Path]:
    """The allow-listed files of the artifact: regular files (no link), within the size caps"""
    out = {}
    total = 0
    for name, required in ALLOWED.items():
        p = artifact / name
        try:
            st = os.lstat(p)
        except FileNotFoundError:
            if required:
                raise PublishError(f"the build has no {name}")
            continue
        if not stat.S_ISREG(st.st_mode):
            raise PublishError(f"{name} is not a regular file")
        # every parent within the artifact is a real directory too
        for parent in Path(name).parents:
            if str(parent) != "." and not stat.S_ISDIR(os.lstat(artifact / parent).st_mode):
                raise PublishError(f"{name}: {parent} is not a directory")
        total += st.st_size
        out[name] = p
    if total > MAX_BUILD_BYTES:
        raise PublishError(f"the build is {total} bytes: more than {MAX_BUILD_BYTES} per build")
    return out


def read_member(archive: Path, member_name: str) -> bytes:
    """One regular file of a .tar.gz, read in memory (never extracted)"""
    try:
        with tarfile.open(archive, "r:gz") as tar:
            for m in tar:
                if m.name.lstrip("./") == member_name:
                    if not m.isreg() or m.size > MAX_MEMBER_BYTES:
                        raise PublishError(f"{archive.name}: {member_name} is not a regular file of a sane size")
                    f = tar.extractfile(m)
                    return f.read(MAX_MEMBER_BYTES + 1) if f else b""
    except (tarfile.TarError, OSError, EOFError) as e:
        raise PublishError(f"{archive.name}: not a readable .tar.gz ({e})")
    raise PublishError(f"{archive.name}: no {member_name}")


def has_version(data: bytes, version: str) -> bool:
    return re.search(rb"(?<![0-9.])" + re.escape(version.encode()) + rb"\x00", data) is not None


def check_versions(files: dict[str, Path], version: str) -> None:
    pkg = files["hub_ota.tar.gz"]
    if read_member(pkg, "VERSION").decode("utf-8", "replace").strip() != version:
        raise PublishError(f"hub_ota.tar.gz: its VERSION is not {version}")
    if not has_version(read_member(pkg, "bin/hub_daemon"), version):
        raise PublishError(f"hub_daemon does not carry v{version}: the version edit did not reach the binaries")
    for image in ("bin/arm/remote_ui.ota.gz", "bin/arm/remote_ui-shared.ota.gz"):
        if image in files and not has_version(read_member(files[image], "remote_ui"), version):
            raise PublishError(f"remote_ui in {image} does not carry v{version}: the version edit did not reach the binaries")


def read_index(tree: Path) -> list[dict]:
    p = tree / "index.json"
    if not p.is_file():
        return []
    data = json.loads(p.read_text(encoding="utf-8"))
    return [b for b in data.get("builds", []) if isinstance(b, dict)]


def vtuple(v: str) -> tuple[int, ...]:
    return tuple(int(x) for x in str(v).split("."))


def check_monotonic(index: list[dict], version: str, sha: str, folder: str) -> bool:
    """True for a re-run (same version, same commit); raises when the version is published for
    another commit or does not grow in its folder: a Hub on that channel installs only a newer
    build. Other folders do not count: two runs started together publish in either order, and a
    Hub that changes channel may install an older build (docs/DEV_BUILDS.md)."""
    for b in index:
        if b.get("version") == version:
            if b.get("sha") == sha:
                return True
            raise PublishError(f"v{version} is published already for another commit ({str(b.get('sha'))[:12]})")
    published = [vtuple(b["version"]) for b in index
                 if b.get("folder") == folder and re.fullmatch(r"\d+(\.\d+)+", str(b.get("version", "")))]
    if published and vtuple(version) <= max(published):
        raise PublishError(f"v{version} is not newer than the newest published build of {folder} "
                           f"(v{'.'.join(map(str, max(published)))}): was the workflow file renamed or the run number reset?")
    return False


def read_list(path: str, kind: type) -> set:
    """A JSON list of numbers or names (the workflow's listings); anything else stops"""
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise PublishError(f"{path}: not a JSON list ({e})")
    if not isinstance(data, list) or not all(isinstance(x, kind) and not isinstance(x, bool) for x in data):
        raise PublishError(f"{path}: not a JSON list of {kind.__name__}")
    return set(data)


def folder_size(path: Path) -> int:
    return sum(p.stat().st_size for p in path.rglob("*") if p.is_file() and not p.is_symlink())


def retention(index: list[dict], open_prs: set[int] | None, branches: set[str] | None,
              keep: str) -> tuple[list[dict], list[str]]:
    """The entries kept and the folders that go. keep: the folder just published (always kept)."""
    kept, gone = [], []
    for b in index:
        folder = str(b.get("folder", ""))
        if folder == keep:
            continue  # replaced by the new entry
        if b.get("kind") == "pr" and open_prs is not None and int(b.get("pr") or 0) not in open_prs:
            gone.append(folder)
        elif b.get("kind") == "branch" and branches is not None and b.get("branch") not in branches:
            gone.append(folder)
        else:
            kept.append(b)
    others = [b for b in kept if b.get("kind") != "nightly"]
    others.sort(key=lambda b: int(b.get("run") or 0), reverse=True)
    # the new build counts among the 10 when it is a pull request or branch build (keep "": a sweep
    # without a new build)
    limit = MAX_KEPT_BUILDS if keep in ("nightly", "") else MAX_KEPT_BUILDS - 1
    for b in others[limit:]:
        kept.remove(b)
        gone.append(str(b.get("folder")))
    return kept, gone


def remove_folders(out: Path, gone: list[str]) -> None:
    for g in gone:
        try:
            g = safe_folder(g)
        except PublishError:
            continue
        shutil.rmtree(out / g, ignore_errors=True)
        parent = (out / g).parent
        while parent != out and parent.is_dir() and not any(parent.iterdir()):
            parent.rmdir()
            parent = parent.parent


def write_index(out: Path, entries: list[dict]) -> None:
    entries = sorted(entries, key=lambda b: (b.get("kind") != "nightly", -int(b.get("run") or 0)))
    # no top-level platform: builds of both platforms are listed, each entry names its own
    (out / "index.json").write_text(json.dumps({"builds": entries}, indent=2) + "\n",
                                    encoding="utf-8")


def sweep(args, current: Path, out: Path) -> list[str]:
    """Retention without a new build: the folders that go (written to out only when there are any)"""
    if not args.open_prs or not args.branches:
        raise PublishError("a sweep needs both listings (--open-prs and --branches)")
    open_prs = read_list(args.open_prs, int)
    branches = read_list(args.branches, str)
    # fail closed: a listing that failed must never sweep every build
    if "main" not in branches:
        raise PublishError("the branch list has no main: the listing failed, nothing is removed")
    index = read_index(current)
    kept, gone = retention(index, open_prs, branches, "")
    if not gone:
        return []
    if out.exists():
        shutil.rmtree(out)
    shutil.copytree(current, out, symlinks=True, ignore=shutil.ignore_patterns(".git"))
    remove_folders(out, gone)
    write_index(out, kept)
    return gone


def safe_folder(folder: str) -> str:
    if folder == "nightly":
        return folder
    m = re.fullmatch(r"pr/([1-9][0-9]{0,5})", folder)
    if m:
        return folder
    m = re.fullmatch(r"branch/(.+)", folder)
    if m and dev_ota_plan.BRANCH_FOLDER_RE.match(m.group(1)) and ".." not in m.group(1):
        return folder
    raise PublishError(f"not a build folder: {folder!r}")


def channel_url(kind: str, pr: str, branch: str, repo: str) -> str:
    if kind == "pr":
        return f"https://github.com/{repo}/pull/{pr}"
    if kind == "branch":
        return f"https://github.com/{repo}/tree/{branch}"
    return f"https://github.com/{repo}/commits/main"


def publish(args, current: Path, out: Path) -> dict:
    """Builds the new tree in out from the published tree in current; returns the new entry"""
    keys_text = (REPO_ROOT / "payload" / "source" / "ota_keys.h").read_text(encoding="utf-8")
    version, sha, kind = args.version, args.sha, args.kind
    if not re.fullmatch(r"\d+\.\d+\.\d+\.[1-9][0-9]*", version):
        raise PublishError(f"not a development build version: {version!r}")
    if not re.fullmatch(r"[0-9a-f]{40}", sha):
        raise PublishError("not a commit id")
    folder = safe_folder(args.folder)
    expect = {"nightly": "nightly", "pr": f"pr:{args.pr}", "branch": f"branch:{folder.split('/', 1)[-1]}"}.get(kind)
    if args.channel != expect or (kind == "pr" and folder != f"pr/{args.pr}") or (kind == "nightly" and folder != "nightly") \
            or (kind == "branch" and not folder.startswith("branch/")):
        raise PublishError("kind, channel and folder do not agree")

    work = Path(tempfile.mkdtemp(prefix="devota_"))
    try:
        signer = build_signer(work)
        check_key(signer, keys_text)
        files = take_files(Path(args.artifact))
        # the platform the build's binaries are for (data from the build, checked against the list)
        # (the whole file, already under the size cap: a name from the list and nothing else)
        platform = PLATFORM
        if "platform" in files:
            platform = files.pop("platform").read_bytes().decode("ascii", "replace").strip()
        if platform not in PLATFORMS:
            raise PublishError(f"the build names an unknown platform: {platform[:40]!r} ({len(platform)} characters)")
        check_versions(files, version)
        index = read_index(current)
        rerun = check_monotonic(index, version, sha, folder)
        for b in index:
            if b.get("folder") == folder and kind == "branch" and b.get("branch") != args.branch:
                raise PublishError(f"{folder} holds the build of branch {b.get('branch')!r}: "
                                   f"{args.branch!r} has the same folder name")

        # the tree: what is published, the new folder replaces its old one
        if out.exists():
            shutil.rmtree(out)
        shutil.copytree(current, out, symlinks=True, ignore=shutil.ignore_patterns(".git"))
        dest = out / folder
        if dest.exists():
            shutil.rmtree(dest)
        dest.mkdir(parents=True)
        manifest_files = {}
        for name, src in files.items():
            (dest / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dest / name)
            md5, h = file_hashes(dest / name)
            manifest_files[name] = {"size": (dest / name).stat().st_size, "md5": md5, "sha256": h}
        built_at = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(args.built_at or time.time()))
        dev = {"channel": args.channel, "kind": kind, "pr": int(args.pr) if kind == "pr" else None,
               "branch": args.branch if kind == "branch" else None, "sha": sha, "run": int(args.run), "built_at": built_at}
        manifest = {"version": version, "ota_installable": True, "platform": platform, "dev": dev, "files": manifest_files}
        (dest / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        (dest / "manifest.json.sig").write_text(sign(signer, dest / "manifest.json") + "\n", encoding="utf-8")
        (dest / "VERSION").write_text(version + "\n", encoding="utf-8")
        url = channel_url(kind, args.pr, args.branch, args.repository)
        (dest / "release.json").write_text(json.dumps({"version": version, "ota_installable": True, "channel": kind,
                                                       "release_url": url}, indent=2) + "\n", encoding="utf-8")
        (dest / "build.json").write_text(json.dumps(dict(dev, version=version, platform=platform), indent=2) + "\n",
                                         encoding="utf-8")
        size = folder_size(dest)
        if size > MAX_BUILD_BYTES:
            raise PublishError(f"the build folder is {size} bytes: more than {MAX_BUILD_BYTES}")

        entry = {"kind": kind, "channel": args.channel, "pr": int(args.pr) if kind == "pr" else None,
                 "branch": args.branch if kind == "branch" else None, "folder": folder,
                 "title": re.sub(r"[\x00-\x1f\x7f]", "", args.title or "")[:200], "version": version, "sha": sha,
                 "run": int(args.run), "built_at": built_at, "platform": platform, "size": size}
        open_prs = read_list(args.open_prs, int) if args.open_prs else None
        branches = read_list(args.branches, str) if args.branches else None
        # fail closed: a listing that failed must never sweep every build
        if branches is not None and "main" not in branches:
            raise PublishError("the branch list has no main: the listing failed, nothing is removed or published")
        if open_prs is not None and kind == "pr" and int(args.pr) not in open_prs:
            raise PublishError(f"pull request {args.pr} is not in the list of open pull requests: the listing failed "
                               "or it was closed meanwhile")
        kept, gone = retention(index, open_prs, branches, folder)
        # 250 MB in all: the oldest pull request and branch builds go first
        def total(entries):
            return size + sum(int(b.get("size") or 0) for b in entries)
        others = sorted([b for b in kept if b.get("kind") != "nightly"], key=lambda b: int(b.get("run") or 0))
        while total(kept) > MAX_TOTAL_BYTES and others:
            b = others.pop(0)
            kept.remove(b)
            gone.append(str(b.get("folder")))
        if total(kept) > MAX_TOTAL_BYTES:
            raise PublishError("the build does not fit in the size limit of the development branch")
        remove_folders(out, gone)
        write_index(out, kept + [entry])
        if not (out / "README.md").exists():
            (out / "README.md").write_text(
                "# Harmony-NG development builds\n\nUntested builds (nightly, pull requests, branches), signed with the "
                "development key. A Hub installs one only on its own development channel. See docs/DEV_BUILDS.md on "
                "main.\n", encoding="utf-8")
        entry["rerun"] = rerun
        entry["removed"] = gone
        return entry
    finally:
        shutil.rmtree(work, ignore_errors=True)


def git(cwd: Path, *a: str) -> str:
    return subprocess.run(["git", *a], cwd=cwd, check=True, capture_output=True, text=True).stdout


def fetch_current(remote: str, dest: Path) -> None:
    dest.mkdir(parents=True, exist_ok=True)
    git(dest, "init", "-q")
    if git(dest, "ls-remote", "--heads", remote, BRANCH).strip():
        git(dest, "fetch", "-q", "--depth", "1", remote, BRANCH)
        git(dest, "checkout", "-q", "FETCH_HEAD")


def push_tree(tree: Path, remote: str, version: str, channel: str, message: str = "") -> None:
    git(tree, "init", "-q", "-b", BRANCH)
    git(tree, "config", "user.name", "github-actions[bot]")
    git(tree, "config", "user.email", "github-actions[bot]@users.noreply.github.com")
    git(tree, "add", "-A", ".")
    git(tree, "commit", "-q", "-m", message or f"Development builds: {channel} v{version} (single squashed commit)")
    # only ota-dev: the explicit refspec names no other branch
    subprocess.run(["git", "push", "-f", remote, f"HEAD:refs/heads/{BRANCH}"], cwd=tree, check=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--sweep-only", action="store_true",
                    help="only remove the builds of closed pull requests and deleted branches (no build, no key)")
    ap.add_argument("--artifact", help="the build job's artifact, unpacked outside the checkout")
    ap.add_argument("--version")
    ap.add_argument("--kind", choices=("nightly", "pr", "branch"))
    ap.add_argument("--channel")
    ap.add_argument("--folder")
    ap.add_argument("--pr", default="")
    ap.add_argument("--branch", default="")
    ap.add_argument("--sha")
    ap.add_argument("--run", type=int)
    ap.add_argument("--title", default=os.environ.get("DEV_TITLE", ""))
    ap.add_argument("--repository", default=os.environ.get("GITHUB_REPOSITORY", "Harmony-NG/harmony-ng"))
    ap.add_argument("--open-prs", help="JSON list of the open pull request numbers (builds of others go)")
    ap.add_argument("--branches", help="JSON list of the branch names of the repository (builds of others go)")
    ap.add_argument("--built-at", type=int, default=0, help=argparse.SUPPRESS)
    ap.add_argument("--remote", help="push the tree to this repository's ota-dev branch")
    ap.add_argument("--current", type=Path, help="the published tree (instead of fetching ota-dev)")
    ap.add_argument("--output", type=Path, help="write the tree here (instead of pushing)")
    args = ap.parse_args()
    if not args.remote and not args.output:
        ap.error("--remote or --output is required")
    if not args.sweep_only:
        missing = [o for o in ("artifact", "version", "kind", "channel", "folder", "sha", "run") if getattr(args, o) is None]
        if missing:
            ap.error("required: " + ", ".join("--" + m for m in missing))
    tmp = Path(tempfile.mkdtemp(prefix="devota_tree_"))
    try:
        current = args.current
        if current is None:
            if not args.remote:
                ap.error("--current is required without --remote")
            current = tmp / "current"
            fetch_current(args.remote, current)
        out = args.output or (tmp / "out")
        if args.sweep_only:
            gone = sweep(args, current, out)
            if not gone:
                print("[+] Nothing to remove: every published build is of an open pull request, a branch or main")
                return 0
            if args.remote:
                push_tree(out, args.remote, "", "", f"Development builds: removed {', '.join(gone)} (single squashed commit)")
            print(f"[+] Removed: {', '.join(gone)}")
            return 0
        entry = publish(args, current, out)
        if args.remote:
            push_tree(out, args.remote, args.version, args.channel)
        if os.environ.get("GITHUB_OUTPUT"):
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as f:
                f.write(f"platform={entry['platform']}\n")
        print(f"[+] {entry['channel']}: v{entry['version']} published ({entry['size']} bytes)"
              f"{' again (re-run)' if entry['rerun'] else ''}; removed: {', '.join(entry['removed']) or 'none'}")
        return 0
    except PublishError as e:
        print(f"::error title=Development build not published::{e}")
        return 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
