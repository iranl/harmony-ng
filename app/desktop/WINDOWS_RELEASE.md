# Windows Setup previews

[Windows Setup preview](../../.github/workflows/windows-setup.yml) builds the unsigned Windows x64 download for the avias8 fork.

**Logitech firmware requires existing owner access.** Setup can detect an untouched Hub by USB but cannot give the PC access. The Hub must already accept its Harmony owner key over SSH. This preview does not create keys or enable SSH. Avoid changing a Hub if you depend on a touchscreen still running Logitech software.

| Your equipment | What to choose |
| --- | --- |
| Supported Logitech Hub that accepts this PC’s owner key | **Set up Hub** over a USB data cable. Confirm the target and Wi-Fi, choose whether to import devices and activities, then review the installation. Choose **Back up settings**, open the verified file location, then **Stop here** to keep the copy. Only **Continue installation** can proceed to firmware installation. |
| Compatible v4 Hub already on Harmony-NG 4.x through 4.0.2 | **Upgrade Harmony-NG** over the same local network with the owner key. Choose **Manage a Hub** to skip firmware changes. |
| Touchscreen already on Harmony-NG | **Update a remote** with the remote’s owner key, USB networking and OpenSSH Client. Hub installation never updates a remote. |
| Companion or Smart Control | Pair and test buttons directly in **Remotes**. No touchscreen update is required. |

See the [Setup backup checkpoint](README.md#save-a-logitech-settings-copy-in-setup-050) or use the [standalone script](../../tools/STOCK_BACKUP_NATIVE.md). The backup step requires an existing trusted-host record and never uploads an archive utility.

Keep the ZIP contents together in a private writable folder outside cloud sync. Keep the old `Hub files/backups` directory when replacing a download. Start with a spare Hub on a trusted network. Never share keys, backups or pairing codes. Run `"Harmony-NG Setup.exe" --preview` in Command Prompt to explore with simulated hardware.

The archive includes an update-only remote helper, the checked payload, documentation and license. The helper hash is pinned into Setup. The Windows release job excludes host Python tools, test signatures, MCP and OTA. Eight handset images are read from the fork’s pinned iOS snapshot. See `Start Here.txt` for third-party credits. The software license does not establish image redistribution rights.

## What triggers a build

| Event in avias8/harmony-ng | Result |
| --- | --- |
| Relevant push to `integration/fork-setup-v4` | Windows checks and a candidate ZIP with SHA-256 in Actions for 14 days |
| Manual run, once the workflow is on the default branch | Same candidate, never publishes |
| New `setup-vX.Y.Z-rc.N` tag on integration history | Rebuild, test, then publish a GitHub **prerelease** with that tag |
| Tag update, branch push, pull request, or failed check | No publication |

X.Y.Z is the **desktop** version from Cargo.toml and N is a positive integer. Reserve the `setup-v*` namespace for approved releases and restrict tag creation to release maintainers in repository rules. A tag push is the publication decision. Never use a firmware `v*` tag for Setup. The Windows job only reads repository contents. A separate Linux job with write access uses the checked pair without running downloaded code, verifies the tag and digest, and creates the prerelease. It never replaces a published release or marks the preview as latest.

## One-time input for each firmware version

The build downloads one public runtime archive from a dedicated GitHub prerelease on the same fork. Prepare it once per firmware version on a trusted machine from the reviewed Hub and remote archives. Keep the output outside the repository. The preparation step checks both source hashes and emits a filtered Hub inventory and the pinned remote payload. Each build independently checks every name and hash. No firmware signing key is required on GitHub.

From the repository root, with `$source` containing both reviewed firmware ZIPs and `$dest` a clean output directory, run

```powershell
python -B app/desktop/scripts/upgrade_runtime.py prepare --source $source --output $dest
```

For 4.0.2 the expected asset is `setup-runtime-v4.0.2.zip` under `setup-runtime-v4.0.2`. After explicit owner approval for this input, attach it to a non-latest prerelease with that name. Clearly label it as a build input. Never upload the source installation archives, a working Hub folder, backups or signing material in its place. Publish this input before the first workflow run. Missing or altered inputs stop the build.

## Local rehearsal

Use Windows x64, the Windows SDK, stable Rust with Clippy, Python 3.14 and PyInstaller 6.22.0. Use a full clone with the fork’s `spike/gpui-ios` history available, including `69616092`. Run from the repository root with the approved runtime in `$dest` and a private, empty output directory in `$download`. Stop on any nonzero exit. These checks use no physical equipment.

```powershell
python -B app/desktop/scripts/test_windows_release.py
python -B app/desktop/scripts/test_package_setup.py
python -B app/desktop/scripts/test_remote_update.py
python -B app/desktop/scripts/windows_release.py photos --folder app/desktop/target/remote-photos
$env:HNG_REMOTE_PHOTOS = (Resolve-Path app/desktop/target/remote-photos).Path
python -B app/desktop/scripts/upgrade_runtime.py helper --source $dest
$env:HNG_REMOTE_SHA256 = (Get-Content app/desktop/target/upgrade-helper/sha256 -Raw).Trim()
$flags = @('--locked', '--release', '--features', 'owner-setup', '--manifest-path', 'app/desktop/Cargo.toml')
cargo test --locked --manifest-path app/Cargo.toml -p hng-core -p hng-plugins -p hng-remotes --features hng-core/remote-update-only --lib
cargo test @flags -- --skip live_scan
cargo clippy @flags --all-targets -- -D warnings
cargo build @flags
python -B app/desktop/scripts/upgrade_runtime.py package --owner-setup --source $dest --output $download
python -B app/desktop/scripts/windows_release.py check --folder $download
```

## Release checklist

1. Confirm the input, version, support scope, license notices and test results. Check a spare compatible Hub and remote before describing a build as hardware-tested. Never include personal pairing data in a release.
2. Push the approved integration commit and review the Windows Actions run. Check the workflow came from the intended commit.
3. After the owner approves **publication**, create a new tag such as `setup-v0.48.0-rc.1` at that commit and push only that tag. Do not reuse a tag after a failed upload. Inspect any partial draft before retrying.
4. Verify both GitHub assets while signed out. Compare the public ZIP SHA-256 with its sidecar and release notes. The Pages guide shows the highest complete Setup preview available in the latest 100 public releases. The build input is never shown as a user download. The guide changes must be deployed from the default branch once.
5. An unsigned ZIP can trigger a Windows warning. The checksum detects a changed download and cannot establish a trusted publisher. Do not ask users to install a test certificate or weaken Windows protection.
