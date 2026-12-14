"""Plan Linux Companion builds and publish only the downloads from the attested job."""

import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path
from string import Template

HERE = Path(__file__).resolve().parent
REPO = "avias8/harmony-ng"
BRANCH = "main"
TAG = re.compile(r"linux-companion-preview-([1-9][0-9]*)")
INSTALLERS = (
    "Harmony-NG-Companion-aarch64.flatpak",
    "Harmony-NG-Companion-x86_64.flatpak",
    "harmony-ng-companion-amd64.deb",
    "harmony-ng-companion-arm64.deb",
)
SUMS = "SHA256SUMS.txt"


def preview_number(ref, event, payload):
    if not ref.startswith("refs/tags/"):
        return ""
    match = TAG.fullmatch(ref.removeprefix("refs/tags/"))
    if not match:
        raise ValueError("Expected linux-companion-preview-N where N is a positive integer")
    if (
        event != "push"
        or payload.get("ref") != ref
        or payload.get("created") is not True
        or payload.get("deleted")
        or payload.get("forced")
    ):
        raise ValueError("Only a newly pushed Companion tag can release")
    return match[1]


def checksums(folder, manifest_hash):
    # No extraction, sourced files, shell patterns or execution of downloaded programs.
    if {p.name for p in folder.iterdir()} != {*INSTALLERS, SUMS}:
        raise ValueError("Expected exactly four Companion installers and SHA256SUMS.txt")
    digests = {}
    for name in (*INSTALLERS, SUMS):
        path = folder / name
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing or invalid file: {name}")
        with path.open("rb") as stream:
            digests[name] = hashlib.file_digest(stream, "sha256").hexdigest()
    expected = "".join(f"{digests[name]}  {name}\n" for name in INSTALLERS)
    if digests[SUMS] != manifest_hash or (folder / SUMS).read_bytes() != expected.encode():
        raise ValueError("Files differ from the attested checksum manifest")
    return digests


def github(*args, data=None):
    return subprocess.check_output(
        ["gh", *args], text=True, input=None if data is None else json.dumps(data)
    ).strip()


def api(endpoint, method="GET", **body):
    args = ["api", f"repos/{REPO}/{endpoint}", "--method", method]
    if body:
        args.extend(["--input", "-"])
    response = github(*args, data=body or None)
    return json.loads(response) if response else None


def validate_source(tag, sha):
    if api(f"commits/refs/tags/{tag}")["sha"] != sha:
        raise ValueError("The Companion tag changed after the build started")
    if api(f"compare/{sha}...{BRANCH}")["status"] not in ("ahead", "identical"):
        raise ValueError(f"The tagged commit is outside {BRANCH}")


def find_release(tag):
    # The by-tag REST endpoint omits drafts. Include them so retries cannot collide.
    ids = github(
        "api",
        f"repos/{REPO}/releases?per_page=100",
        "--paginate",
        "--jq",
        f'.[] | select(.tag_name == "{tag}") | .id',
    ).splitlines()
    if len(ids) > 1:
        raise ValueError(f"Ambiguous release for {tag}")
    return api(f"releases/{int(ids[0])}") if ids else None


def verify_release(release, tag, sha, notes, digests, *, allow_missing=False):
    if (
        release["tag_name"] != tag
        or release["target_commitish"] != sha
        or release["author"]["login"] != "github-actions[bot]"
        or not release["prerelease"]
        or (release["body"] or "").replace("\r\n", "\n").strip() != notes.strip()
    ):
        raise ValueError("Refusing to change a release outside this workflow run")
    pending = set(digests)
    for asset in release["assets"]:
        name = asset["name"]
        if (
            name not in pending
            or asset["state"] != "uploaded"
            or asset.get("digest") != "sha256:" + digests[name]
        ):
            raise ValueError(f"Unexpected or mismatched GitHub asset: {name}")
        pending.remove(name)
    if pending and not (allow_missing and release["draft"]):
        raise ValueError("GitHub release is incomplete")
    return sorted(pending)


def publish(folder, number, sha, run_id, manifest_hash):
    tag = f"linux-companion-preview-{number}"
    digests = checksums(folder, manifest_hash)
    version = (HERE.parent / "assets/companion-version.txt").read_text("ascii").strip()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError("Expected a numeric Companion version in assets/companion-version.txt")
    template = Template((HERE / "companion" / "release-notes.md").read_text())
    notes = template.substitute(version=version, tag=tag, sha=sha, run=run_id, repo=REPO)
    validate_source(tag, sha)
    release = find_release(tag)
    if release is None:
        release = api(
            "releases",
            "POST",
            tag_name=tag,
            target_commitish=sha,
            draft=True,
            prerelease=True,
            make_latest="false",
            body=notes,
            name=f"Harmony-NG Companion for Linux · Preview {number}",
        )
    path = f"releases/{release['id']}"
    missing = verify_release(release, tag, sha, notes, digests, allow_missing=True)
    if missing:
        # No --clobber. Reuse only a draft from this run with matching uploaded bytes.
        github("release", "upload", tag, "--repo", REPO, *(str(folder / f) for f in missing))
        release = api(path)
        verify_release(release, tag, sha, notes, digests)
    if release["draft"]:
        validate_source(tag, sha)
        release = api(path, "PATCH", draft=False, prerelease=True, make_latest="false")
    verify_release(release, tag, sha, notes, digests)
    if release["draft"]:
        raise ValueError("Release is still a draft")
    print(f"Verified https://github.com/{REPO}/releases/tag/{tag}", flush=True)
    # The workflow token's release event does not automatically start a Pages build.
    api("dispatches", "POST", event_type="linux-companion-released", client_payload={"tag": tag})


def main():
    env = os.environ
    if env["GITHUB_REPOSITORY"] != REPO:
        raise ValueError("Unexpected repository")
    number = preview_number(
        env["GITHUB_REF"], env["GITHUB_EVENT_NAME"], json.loads(Path(env["GITHUB_EVENT_PATH"]).read_text())
    )
    if sys.argv[1:] == ["plan"]:
        if number:
            subprocess.run(
                ["git", "merge-base", "--is-ancestor", env["GITHUB_SHA"], f"origin/{BRANCH}"], check=True
            )
        print(f"preview={number}")
    elif sys.argv[1:] == ["publish"] and number:
        publish(Path("downloads"), number, env["GITHUB_SHA"], env["GITHUB_RUN_ID"], env["MANIFEST_SHA256"])
    else:
        raise ValueError("Publication requires a new Linux Companion tag")


if __name__ == "__main__":
    main()
