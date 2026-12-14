# Harmony-NG Setup and Companion (desktop)

Windows Setup guides owners through Hub installation without a terminal.
It is written in Rust with [GPUI](https://gpui.rs/).

## Save a Logitech settings copy in Setup 0.50

Use a spare Logitech Hub that already accepts your owner key over an existing
trusted SSH connection. Keep the Hub on the same local network. Open **Set up
Hub** with one USB data cable attached, check the address, keep Wi-Fi and choose
whether to bring your equipment over. On the **Install** step, choose **Back up
settings** (or **Back up Hub settings**). This step saves settings only.

Setup checks the USB identity against the authenticated session before and after
the export. If asked, select the existing trusted-hosts file for that Hub. A
changed key is a stop condition. Setup does not add, replace or remove trust
records during this step. If the Hub lacks TAR, Setup tries to construct a TAR
on this computer from two matching inventories and exact-length reads. The
fallback requires file metadata and `cat`. It can use the existing shell to list
folders if `find -print0` is missing. No backup helper is uploaded.

Setup verifies the archive and a SHA-256 file before displaying the saved path.
Both folders are required. A cache with no files is accepted only if the Hub
confirms the mounted directory is empty twice. **Show in File Explorer** or
**Show in Finder** locates the files. Keep both files together in a second
private location. A settings export is separate from firmware recovery and
does not test a restore.

- **Stop here** returns home and keeps the files. Closing after verification
  also preserves them.
- **Continue installation** rechecks the backup and selected unit. Choose it
  only when you intend to change firmware.
- A failed check offers no skip. **Retry backup** uses a fresh name and leaves
  prior copies untouched. If the Hub cannot supply the required information,
  leave it on Logitech firmware.

Windows stores the files in `%LOCALAPPDATA%\Harmony-NG\Backups\Logitech`.
On macOS the base is `~/Library/Application Support/Harmony-NG/Backups/Logitech`.
On either platform Setup uses a separate private folder per Hub. Keep this
folder and all existing recovery directories outside cloud sync. For a
computer without Setup, see [standalone settings backup](../../tools/STOCK_BACKUP_NATIVE.md).

For an offline rehearsal use `--preview` with `HNG_DEMO` set to
`install-backup-no-tar`, `install-backup-no-find`, `install-backup-trust`,
`install-backup-empty`, `install-backup-no-tools`, `install-backup-no-metadata`,
`install-backup-interrupted`, `install-backup-missing` or
`install-backup-truncated`. The sample goes to a temporary folder. These cases
end at a simulated confirmation boundary. They never run an installer.

In the Windows account review build, choose **Manage a Hub → Hub access** to
sign in, manage remembered devices or forget a local account. Read the
[Hub account and Bitwarden guide](../../docs/WINDOWS_HUB_ACCOUNTS.md) and
[client integration notes](../../docs/MAC_HUB_ACCOUNT_HANDOFF.md). These additions
are separate from the published preview.

**The [Windows preview](WINDOWS_RELEASE.md) requires existing owner access.**
A Hub on Logitech firmware must already accept this PC’s Harmony owner key
over SSH. Connecting an untouched Hub with a USB data cable allows detection
only. For an existing Harmony-NG v4 Hub, choose **Upgrade Harmony-NG** over
Wi-Fi or **Manage a Hub** to leave its firmware unchanged. Touchscreen updates
require a remote that already runs Harmony-NG. If you rely on a Logitech
touchscreen, keep it and the Hub together on Logitech software.

**Mac Setup is experimental.** Fresh installation is blocked on the test Mac.
The signed Apple silicon bundle passed offline preflight, but macOS and Setup
did not detect a supported Hub over USB. Existing-Hub Wi-Fi upgrades have only
been simulated on that Mac. Avoid using Mac Setup on your only working Hub.
Touchscreen remote installation is a separate operation.

For Hub sign-in on Apple devices, see [Apple Password AutoFill](../apple-passwords/README.md)
for the Bitwarden URI and signing requirements. Only a signed build with the associated domain can suggest saved Hub logins.

## Devices and Remotes

Both desktop apps share the same equipment screens. In Setup, choose **Manage**
and open **Devices** or **Remotes**, then sign in to the selected Hub. In
Companion, administrators can use **+** beside Devices or **Add or manage
remotes** on the Remotes page. Switch between the tabs without signing in again.

- **Find infrared device** opens the [Harmony IR Archive](https://github.com/pickysysadmin/logitech-harmony-ir-archive).
  Browsing the public archive requires internet access. The app fetches the brand
  and model lists separately from the authenticated Hub connection. Searches
  filter those lists locally. Select the model, review supported Pronto commands,
  choose a unique name and select **Add to Hub**. This creates a separate IR
  device. No buttons are sent. If a write is interrupted, refresh and check
  what was saved before retrying.
- **Network plugins** lists device plugins. Review the source and version before
  installing. Choose **Set up** to fill in settings declared by an active plugin.
  For Apple TV, select an existing endpoint or pair by address and PIN. You can
  combine with an eligible Apple IR device or keep a separate entry. Hidden
  entries may still be used by old bindings.
- **Pair Harmony** uses a free RF slot. Touchscreen firmware is separate.
  **Remote plugins** includes the PS3 Blu-ray input profile on compatible Hubs.
  Restoring its profile and pairing the handset are separate steps.
  **Map buttons** opens the [photo mapper](../../docs/INPUT_MAPPER.md) in
  both apps for the PS3 input. Choose activities, Matter buttons or device
  commands. Companion also maps supported Harmony radio remotes.
- Device removal, unpairing and plugin removal each require confirmation.
  Deleting a device removes its learned commands. Uninstalling a plugin can
  erase settings and pairing data. Resolve any activity or mapping references
  first. Matter retains its own setup path.

For an offline walkthrough, start Setup with `--preview` and
`HNG_DEMO=plugins-equipment`, or use Companion's demo. The archive, devices,
pairings and plugin operations in these previews are simulated in memory.
The optional `equipment::tests::public_archive` test reads the public archive
and writes only to the in-memory simulator.

## Pebble smartwatch

In Setup, choose **Manage Hub → Plugins**, select the Hub and choose **Pebble
smartwatch**. You can open the guide before signing in. The watch uses its
paired phone to reach one Harmony-NG 4.x Hub. It does not use a Hub plugin,
an RF slot or Bluetooth pairing with the Hub.

1. Bring your own `Harmony-NG-1.0.0.pbw`. **Check a PBW file** compares its
   length and SHA-256 on this computer. Setup does not download, bundle,
   install or upload the watchapp. If the file is missing or can't be read,
   choose a local copy. If it fails verification, stop and get the original.
2. Pair your watch in the Pebble mobile app. Open or share the verified file
   on the phone. Choose Pebble if offered and confirm the installation there.
   If the phone cannot open the file, use the supported local installation
   method for your Pebble mobile app. Open Harmony-NG on the watch and select
   **Try demo**. Press Back from Activities to leave the demo.
3. Choose **Phone settings** in Setup. Check the Hub name and address. Keep
   the phone on the same trusted Wi-Fi and open Harmony-NG settings in Pebble.
   **Copy address** rechecks the Hub and copies only the private IPv4 address
   or single-label `.local` name and port 8089 to this computer's clipboard.
   If verification fails, select the Hub again from discovery.
4. **If sign-in is on, keep it on and use the offline demo.** Setup cannot
   securely provision a Pebble User token yet. Never use the **Connect
   another app** admin key for a watch.
5. If the Hub **already has sign-in off**, use **Forget hub and token** first
   to clear any saved access. Leaving the field blank alone can reuse a saved
   token. Enter the verified address, leave the token empty and tap **Connect
   hub**. Allow local network access if prompted. HTTP is unencrypted.
6. After changing the Hub's configuration, choose **Refresh** on the watch.
   To disconnect, use **Forget hub and token** on the phone and revoke any
   earlier dedicated token in the Hub's **Users & Auth** settings.

Use `--preview` with `HNG_DEMO=plugins-pebble` or
`HNG_DEMO=plugins-pebble-open` to review both sign-in states with a simulated
Hub. See the [integration checks](../../docs/PLUGIN_LIBRARY.md#pebble-smartwatch)
for the reviewed file and security limits.

## Linux

For a Hub already running Harmony-NG, [install Companion on its own](linux/companion/README.md).
The [Companion workflow](../../.github/workflows/linux-companion.yml) builds and tests both
CPU architectures without downloading the Setup runtime or assembling firmware. Run these
commands from `app/desktop` on Ubuntu 24.04 with its build dependencies and the user-installed
Freedesktop Platform 26.08. The last step installs and removes the beta on a disposable test
account and runs both packages on private X11 and Wayland displays.

```sh
cargo build --release --locked --features companion --bin harmony-ng-companion
python3 linux/package_companion.py
linux/check-companion.sh target/companion-downloads target/release/harmony-ng-companion
```

The standalone packages use `io.github.avias8.harmonyng.companion` for desktop integration.
The Debian package owns `/usr/bin/harmony-ng-companion-app`. The existing Setup package
retains its own command, desktop file and icon. Both share the same Rust implementation.
The Flatpak uses the beta branch and requests network, display, shared IPC and rendering access.
Branch pushes produce tested builds, checksums and GitHub build attestations.
Pushing a new `linux-companion-preview-N` tag on the Linux branch's history also publishes
the [standalone Companion preview](linux/COMPANION_RELEASE.md) and updates the download page.

See the [Linux guide](linux/LINUX.md) for downloads, USB checks and the hardware testing limits.
Both programs support X11 and Wayland. From this directory with the dependencies listed in
[the Linux build](../../.github/workflows/linux-desktop.yml), try either simulation.

```sh
cargo run --locked --bin harmony-ng-setup -- --preview
cargo run --locked --features companion --bin harmony-ng-companion -- --preview
```

For full packages, use Ubuntu 24.04 on the target architecture. The workflow verifies the
approved firmware input, bundles the first-install touchscreen helper with PyInstaller 6.22.0,
pins its digest in Setup and builds both apps. It checks the unpacked downloads outside the
checkout, including firmware tampering, simulated installs, a loopback Hub and software-rendered
X11 and Wayland sessions. The build does not access physical USB devices or publish a release.

To build from this source on the target CPU, install the build and test dependencies from
the workflow, including PyInstaller in a virtual environment. From `app/desktop` with that
environment active, run the following. The script verifies the downloaded runtime against
its pinned SHA-256 before unpacking. The helper digest must be set before Cargo builds Setup.

```sh
gh release download setup-runtime-v4.0.2 --repo avias8/harmony-ng --pattern setup-runtime-v4.0.2.zip
python linux/package.py helper setup-runtime-v4.0.2.zip
export HNG_REMOTE_SHA256="$(cat target/remote/sha256)"
cargo build --release --features companion --bins --locked
python linux/package.py package setup-runtime-v4.0.2.zip
linux/check-packages.sh target/downloads
```

The last command checks both first-install capabilities, validates the desktop files and USB
rule, and runs the applications under Xvfb and headless Sway. The Setup test reads the
simulated windows with Tesseract and exercises a touchscreen conversion and a Hub installation.
The Companion test talks to a local HTTP and WebSocket fixture. Screenshots stay in
`target/downloads/screens`.

## Offline remote artwork

For a local build, set `HNG_REMOTE_PHOTOS` to the absolute path of the iOS
`app/gpui-ios/assets/products` directory from `spike/gpui-ios` at `69616092`.
Run `cargo test --locked` in this directory to check the photo dimensions and key
positions, then run `cargo run --locked -- --preview` with `HNG_DEMO=remotes-lit`.
The eight remote PNGs are embedded at compile time and require no network access.
The Ultimate One shares the Ultimate image and the Pro 2400 shares the Elite
image, as on iOS. Unidentified remotes use the shared drawings.

Windows preview builds use the pinned photo set. Source credits are in
`Start Here.txt`. Third-party images are separate from the code license.
Redistribution rights for the Logitech and Newegg images are unconfirmed.
Linux debug builds use the in-tree photos. For a Linux release with drawn handset cards,
leave `HNG_REMOTE_PHOTOS` unset. Cargo rebuilds when
the variable changes.

### Simulated walkthroughs

Run `HNG_SIMULATE=1 HNG_DEMO=handset-ready cargo run --locked` in this directory.
Change the demo name to preview a different step without connecting any hardware.

- `install-keep` selects the import option before installation.
- `handset-connect`, `handset-checking`, `handset-ready`, `handset-installing` and
  `handset-done` show the Ultimate installer. Use `handset-stock` and `handset-owner`
  to check the USB access and owner key messages.
- `remotes-elite`, `remotes-ultimate`, `remotes-buttons` and `remotes-ps3-lit` show
  each model group with Select pressed. Try `remotes-fallback` for an unidentified remote.
- `plugins-device-apple-tv` shows PIN entry for a simulated Apple TV.

## Why GPUI

- **One language with the Hub code.** The screens call `hng-core`, the code of the `hng`
  command-line tool, in the same program: a progress bar for a flash write is a callback, not a
  stream of events between two processes.
- **The same look on every system.** GPUI draws everything on the GPU (Metal on macOS, DirectX
  on Windows) instead of using each system's web view.
- **The design is `docs/UI_DESIGN.md`.** Its colour tokens are in `src/theme.rs`; the type
  sizes, radii and the wizard (top bar with "Step n of m", one segment per step, one question
  per screen) follow its sections 4, 5 and 10.2. Animations honour the system's "reduce motion"
  setting (GPUI does this for every animation).

GPUI is before 1.0 and changes between releases, so the version is pinned (`gpui` and
`gpui_platform` 0.3). GPUI Kit's components are not used: they depend on another GPUI package
(`gpui-pre`), and the installer's components are few and drawn to the design above.

## Status

The start screen detects the USB Hub. **Set up Hub** opens the wizard for a Hub running
Logitech firmware with existing owner access. **Manage a Hub** opens Matter, Plugins,
Remotes, Update and Recovery over Wi-Fi.

| Step | Screen |
|---|---|
| 0. Start | Detect the Hub and show connection help or the next action. |
| 1. Connect | Confirm the Hub, then choose **Check Wi-Fi**. |
| 2. Wi-Fi | Keep the network or join another over USB. Choose **Review install** to see the target and decide whether to keep the existing setup. Setup pauses for a verified backup before you can choose to install. |
| 3. Install | Choose **Back up settings**, check the saved file and use **Stop here** for backup alone. Only **Continue installation** starts the remaining steps. The system recovery copy remains a separate safeguard. |
| Hub access (Windows review build) | Check the same Hub after installation, create its local account or sign in, then connect other clients. Skip to continue without configuring sign-in. |
| 4. Matter | Optional. Review the Hub’s activities, set up the bridge and pair a home app, or skip this step. |
| 5. Plugins | Optional. Choose device plugins such as Apple TV or Roku. |
| 6. Done | Check the version and address, check your remotes or finish in Setup. Advanced web settings are optional. |

The installer stores earlier stock archives and system recovery directories in `backups/hub-<fingerprint>/` under the unpacked release (inside `Hub files` in a Setup download). Keep this folder private and preserve it when upgrading. Recovery checks the factory ID in each partition backup, including older flat directories, independently of the network address. Unidentified legacy stock archives stay on disk and are excluded from automatic selection. The original CLI tools may need the explicit path to a scoped archive.

For the original v4.0.0 prerelease, Setup recognizes the published v4 image and binary hashes when the platform marker is absent. Other builds need their platform marker. To check a real stock Hub without starting an installation, set `HARMONY_NG_FOLDER` to the unpacked release and `HNG_TEST_ADDRESS` to the selected Hub's address. Run `cargo test check_selected_stock_hub_without_installing -- --ignored --nocapture` from this directory. This reads USB and network status, checks local files and matching partition backups, and tests writing a temporary file on the computer.


The Hub drawn at the left of each screen (`src/hub_art.rs`) shows what the Hub is doing, by the
colour of its light and its rim, its glow and its motion: the light breathes while the app waits for
you; sonar rings while it looks for the Hub; Wi-Fi arcs while the Hub tries a network; dots fall into
the Hub while files are copied to it and rise out of it while it is backed up; an amber comet circles
it, its glow quick, while its flash is written; its light goes out and comes back while it restarts;
green, with one burst, when it answers; rose with one shake at a stop, amber and blinking at a stop to
act on at once. A running phase's look comes from what it says it is doing (its progress line).

The update and the recovery (`src/flows.rs` for the screens, `src/maintain.rs` for the work) work
over the network, with this computer's SSH key:

| Step | Screen |
|---|---|
| 1. Hub | Done: the Hubs in this computer's SSH host key file, or an address; Continue looks at the Hub over SSH (its system, Harmony-NG's version, its MAC) |
| 2. Update | Done: the Hub's version and system against this release's, the power warning, then five phases: reach the Hub, back up its setup (`hng_core::hub::config_backup`), update its system where it differs from the release (`hng_core::hub::system::install`, then the restart and the wait), bring Harmony-NG to the release (`hng_core::hub::deploy`, its system check on) and check that it answers |
| 2. Recover | Done: the ways this Hub can have, with the backups this computer holds for it, newest first: put back a setup backup (`hng_core::hub::setup_restore`, optionally with the network settings), go back to the Logitech firmware from the partitions the switch saved (`hng_core::hub::rollback`, about 20 minutes), or put back the Logitech setup on a Hub on the Logitech firmware that answers SSH (`hng_core::hub::restore_stock`, Dropbear kept) |
| 3. Done | Done: what was done, from which backup, and the web UI when Harmony-NG answers |

The plugin library (`src/plugins.rs` for the screens and the work, `hng_core::hub::plugins` for the
Hub's REST API over the calls, checks, catalog and wording of `app/plugins`, the crate shared with
the phone app: `docs/PLUGIN_LIBRARY.md`) works over the network, with the Hub's admin account; no SSH key is needed:

| Step | Screen |
|---|---|
| 1. Hub | Done: as above; Continue reads the Hub's sign-in state (`GET /api/auth/me`) |
| 2. Plugins | Done: a Hub with its sign-in off is offered to turn it on, with an admin account made here (the Hub installs plugins only with sign-in on, since a plugin runs as root); a Hub with it on asks for the account. Setup clears the password fields after use. A one-time session stays in memory. On Windows you can opt into remembering a separate, revocable grant in Credential Manager. Then the library: the plugins built into this app (`app/plugins/plugins.json`, with SHA-256 pins for Apple TV and the separately displayed Matter bridge), the Hub's own marketplace, and what the Hub has that neither lists, each with Install, Update or Remove. Free space for plugins is shown, and an install that would not fit (its unpacked size and the Hub's 256 KB reserve) is stopped before anything is sent. The Hub downloads the archive itself and checks it |
| 3. Done | Check what was installed. Use the separate Matter screen for home apps. |

The remotes screen (`src/remotes.rs` for the screen, `src/remote_art.rs` for the drawings,
`hng_core::hub::remotes` and `hng_core::hub::live` for the Hub; the remotes' layouts, the key
names and the words are in the shared crate `hng-remotes`, used by the iOS and Mac app too, spec in
`docs/REMOTES_SCREEN.md`):

| Step | Screen |
|---|---|
| 1. Hub | Done: as above; Continue reads the Hub's remotes (`GET /api/rf/status` and `/api/bt-status`) |
| 2. Remotes | Done: with sign-in on, authenticate to the selected Hub. Windows can reuse the current setup session for the same verified unit, subject to the Hub’s permissions. Then each remote the Hub knows, drawn as its kind of remote (the Harmony radio remotes, the Bluetooth remote, the PS3 Blu-ray remote): over the Hub's WebSocket (`/ws`), a key pressed on it lights on its drawing and the remote glows; a key not on the drawing is named under it. Unchecking "Listening" asks, then unpairs the remote on the Hub (by its slot for a radio remote). A Hub that knows the PS3 remote and has none shows how to pair it, and Pair. The link to the Hub comes back by itself every few seconds |

None of these has run from the app on a real Hub yet. A Hub reset to its factory state needs the
root over USB before its Logitech setup can go back: `hng hub root`, then the recovery here or
`hng hub restore-stock`.

The first screen only reads the Hub (`hng_core::hub::status::over_usb`). The one write so far is
the Wi-Fi settings, when Connect is pressed; the password leaves the screen once the Hub has
joined, and the field never copies it to the clipboard.

The text fields are GPUI's `examples/input.rs` (Apache-2.0) adapted in `src/text_field.rs`,
with a password mode: GPUI has no ready-made field.

## Preview and download candidates

For automated unsigned Windows previews, see [Windows Setup releases](WINDOWS_RELEASE.md). This channel has a separate build, release tag and firmware input.

From this directory, run `cargo run --locked -- --preview` for a simulated Hub already
connected to Wi-Fi. Check for the amber **Preview · Simulated Hub** label. Use made-up
credentials. Launching without `--preview` uses real hardware by default.

The manual [Setup downloads workflow](../../.github/workflows/setup-downloads.yml)
tests the shared libraries and Setup, then produces Windows x64 and Apple Silicon ZIPs
and SHA-256 files as seven-day workflow artifacts. It has read-only repository
permissions. There is no tag trigger or publishing step. The Windows build is unsigned.
The Mac build is signed ad hoc and has no notarization. Review signing, licensing and
real-device results before public distribution.

To reproduce a candidate, run the native build and packaging commands from this directory
with Python 3.14 and PyInstaller 6.22.0 on the build machine.

```sh
# Build the bundled remote helper first (add --remote-zip PATH for local testing).
python -B scripts/build_remote_helper.py
# Windows x64, PowerShell
$env:HNG_REMOTE_SHA256 = (Get-Content target/remote/sha256 -Raw).Trim()
cargo build --locked --release
# On Apple Silicon use this instead
export HNG_REMOTE_SHA256="$(cat target/remote/sha256)"
sh scripts/build-mac.sh

# Both platforms
python -B scripts/test_package_setup.py
python -B scripts/package_setup.py --output target/downloads
```

The script downloads the fork's Hub 4.0.2 prerelease ZIP from the
`hub-v4.0.2` tag. Before publication or for an offline build
pass `--hub-zip PATH` pointing to the original ZIP. Both paths check the SHA-256 before
extraction. Update `assets/hub-version.txt` and the digest together when changing payloads. Keep
`Cargo.toml` and the Mac short version in `macos/Info.plist` in sync.

Only the native app, bundled remote helper, license, instructions and verified Hub files go into a clean staging
directory. Setup runs `--check-bundle` from a fresh extraction without starting the UI,
USB or network discovery. It must accept the full bundle and reject a copy missing the
recovery utility. Verify the sidecar against the ZIP before sharing. Extract the full
folder to a private writable location outside cloud sync. Preserve `Hub files/backups`
when moving or upgrading.

### Local Windows signing rehearsal

Run `scripts/sign_windows_test.py` on Windows x64 for a local test of the
existing-remote upgrade build. This opt-in command requires an untrusted,
self-signed code signing certificate named `CN=Harmony-NG Local Test Only`
in the current user's Personal store. Keep its key non-exportable. Never
add it to Trusted Publishers or Trusted Root Certification Authorities.

Use the Windows SDK's x64 SignTool, the certificate thumbprint, a reviewed
existing-remote helper and its original SHA-256, and the pinned local Hub ZIP.
From the desktop directory in PowerShell, with these values assigned, run

```powershell
python -B scripts/sign_windows_test.py --signtool $tool --thumbprint $thumbprint `
  --helper $helper --helper-sha256 $reviewedSha256 --hub-zip $hubZip --output target/local-test
```

The script signs a temporary copy of the helper, embeds the signed hash in
a fresh offline release build with the `upgrade-only` feature, then signs Setup.
That build cannot install on a stock Hub. It checks both files before
packaging and again after extraction. The normal bundle checks still run, and
the extracted Setup must report an upgrade-only build.
The ZIP name ends in `-local-test.zip`. Windows should report an untrusted
root. This test build has no timestamp or public publisher trust. Keep it
local and keep the Hub firmware signing key separate.

### Fork preview checks

Run `--preview` with `HNG_DEMO=plugins-fork` for both cards,
`plugins-no-ipv6` for a blocked bridge, `plugins-other-source` for a protected
Apple TV installation, or `plugins-matter-paired` to verify codes disappear.
Use test data only. The simulator does not contact a Hub.

Install and Update require the final Hub version to match the unpacked release.
Restore checks that the Hub is running again without expecting a firmware change.
Download the next Setup build from the fork's releases to update Hub firmware.
Choose **Manage an existing Hub** → **Update**. Keep the Hub powered and leave
Setup open through the restart. If the system image needs more space, Setup can
temporarily save the icon archive on this computer. It checks the Hub identity
and the copy's SHA-256 before removing the archive, then verifies the restored
file on the same Hub. It never clears plugins or pairings to make space.

If interrupted, keep the Setup folder and its backups, including `pending-icons`.
Retry Update from the same copy of Setup on that computer. A different icon
archive on the Hub stops restoration and the saved copy stays in the backup.
The command line offers this option with `hng hub update <ip> --yes --use-icon-space`.

### Pair a home app or recover the Matter setup code

After installation, Matter comes before device plugins. Both steps are optional.
For an existing Hub, choose **Manage Hub** (or **Manage an existing Hub**) → **Matter**.
Select the Hub and sign in on the computer with its SSH key. Review the activities before
sharing them. If they came from a previous owner, skip pairing and edit them in the Hub
web interface first. Installing, updating and removing Matter are on this screen.

- If prompted, install Matter. Otherwise choose **Show pairing code** to check the bridge.
  An unpaired bridge shows the QR and numeric code when available. Select Apple Home,
  Google Home or Amazon Alexa for instructions. Alexa compatibility is unverified.
- If pairing failed or timed out, choose **Start pairing again**. This restarts the unpaired
  bridge and opens a new 15-minute window. No reinstall is needed.
- If a pairing remains after removing the bridge from your home, choose **Check pairing again**.
  Setup withholds the original code until all pairings are gone. To add another app, get a
  sharing code from the connected home app. Removing Matter deletes its stored data and pairings.

Matter 0.3.1 requests
IPv6 from the Hub when it starts. Setup checks for an IPv6 address on a network
interface and verifies the bridge owns its UDP 5540 socket before offering a
QR code. If Wi-Fi is still reconnecting, wait a few seconds and choose
**Check again**. Existing homes stay paired on the Hub. Confirm those homes
can reach the bridge from their home apps.

### Firmware channels

The Hub and remote use the avias8 update channels and release public key.
This candidate requires a signed feed before wireless updates will be available.
Setup pins Apple TV 1.1.0 and Matter 0.3.1 from avias8. Newer installed versions stay in place. Other devices can use community catalogs. Removing a plugin deletes its saved data and may require pairing again.

### Upgrade an existing Harmony-NG Hub

Choose **Upgrade Harmony-NG** on the first screen. Use a computer with the Hub’s
existing owner key on the same network. Select a discovered Hub or type its address.
The app supports v4 Harmony-NG 4.x installations on the current partition layout, up
to the bundled version. A matching version number alone does not prove which build
is installed. An older layout, a newer release or a different platform needs separate review.

1. Check the address and target release. **Back up and upgrade** saves the Hub settings
   on this computer, compares the system images and deploys the bundled avias8 files.
   Keep the Hub powered. A retry after only the final check failed repeats verification
   without rewriting firmware. Setup checks the Hub identity, reported version, and
   pinned SHA-256 digests of the Hub and RF programs.
2. **Set up Matter** uses the same Hub. Sign in, review the activities, and choose
   Install Matter, Update Matter or Check pairing. A ready, unpaired bridge can show
   a QR code and manual code. Finish adding it in your home app. The summary reports
   a saved pairing only after the bridge confirms it. Alexa is experimental.
3. **Touchscreen with Harmony-NG** updates one authorized remote at a time over USB.
   It needs the remote’s owner key, USB network access and OpenSSH. Confirm the backup
   and update separately. Companion and Smart Control go straight to **Pair or test buttons**.
   A button event confirms that a paired remote responded. The event does not attest
   to its firmware. Stock touchscreen conversion is outside the upgrade guide.
4. Review the results before finishing. Matter and remote setup are optional and
   can be revisited without rerunning the Hub update.

Preview the flow with HNG_SIMULATE=1 and HNG_DEMO=update-run. Individual previews
include update-hub, update, update-matter, update-bridge, update-qr, update-remotes,
update-usb, update-summary (skipped) and update-done (completed).
For a build restricted to existing touchscreen installations, compile Setup with
HNG_EXISTING_REMOTES_ONLY=1 and pin the matching update-only helper.

### Touchscreen installation

**Installing the Hub does not install remote firmware.** Ultimate, Ultimate One, Ultimate Home,
Touch, Elite, 950 and Pro 2400 each need Harmony-NG on the handset to work with the Hub.
Setup warns before installation and checks active RF slots after the Hub starts. If the
Hub requires sign-in or the radio is still starting, use **Check your remotes** to check again.

**Firmware unconfirmed** means the Hub has no usable software version for that remote.
Wake it and watch the Remotes screen before deciding whether to install anything.
**USB update needed** means the Hub reports older software that needs a USB update before
wireless updates are possible. Neither warning starts an install.

On the Hub installation review screen, choose **Check a remote** before changing the Hub.
Leave the Hub connected and use a second USB data cable for one charged touchscreen remote.
With only one USB port, check the remote first from **Set up a remote** on the start screen.
You can also choose **Remotes → Install remote software** for an existing installation.

Choose **Check remote**. Checking does not start an installation. If Setup offers
**Install Hub only** and you rely on the remote, go back and keep the Hub on Logitech
software for now. The review describes the last remote checked. Check each one separately.

- **Logitech USB mode** supports a read-only check. Setup shows the model and firmware
  when the handset provides valid identity information. The separate stock conversion
  is unverified on physical remotes and changes the remote before any backup. Setup
  does not automatically update older Logitech firmware. If you rely on a stock
  remote, keep the Hub and remote on Logitech software. Do not reset a working remote.
- **First install** requires an already authorized USB network connection and owner key.
  Setup checks the identity again after reconnecting. Choose **Back up and install**
  to replace the Logitech interface with Harmony-NG.
- **Update** is a separate confirmation for an existing installation.

Setup verifies the backup before replacing the interface, checks the same unit and
installation type again, then verifies both files and the running UI. Return to the Hub
review or use **Choose a Hub** to test your remote on an existing Harmony-NG Hub.

Remote backups live in Harmony-NG/Backups/Remotes under LocalAppData on Windows or
Library/Application Support on macOS. Keep these files private.

### Pairing in Setup

Open **Manage an existing Hub → Remotes** and select the Hub. Sign in if asked.
Press a button first. If it lights up on the remote card, you are finished.

1. Choose **Pair remote** and check the Hub address. Put only the intended handset in pairing mode.
2. On a touchscreen running Harmony-NG, open **Settings → System → RF Pairing & Link →
   Start Pairing to Hub**, then choose **Start search** in Setup. For Companion or Smart
   Control, choose **Start search** first, then hold **Menu** and **Mute** until the light
   flashes rapidly. These two models need no USB installation.
3. The Hub listens for 30 seconds. Setup checks for a free slot and waits for that slot to
   become active. Test a button to confirm which handset was added. If the search times
   out, check the list before retrying. Setup never removes a remote to make room.

To preview without hardware, use HNG_SIMULATE=1 and set HNG_DEMO to handset-stock,
handset-first-install, handset-update, install-stock-remote or remotes-pair.

### Packaging remote software

Before building a distributable Setup, run scripts/build_remote_helper.py using
Python 3.14 with PyInstaller 6.22.0. Use --remote-zip for an offline build.
Set HNG_REMOTE_SHA256 to the contents of target/remote/sha256 when compiling Setup.
The app checks the embedded digest before starting the helper. The helper bundles
the runtime, so the user needs OpenSSH but no Python installation.

## Build and run

The desktop app has its own workspace and lockfile. GPUI requires a newer compiler
than the Rust 1.87 minimum for `hng` and `hng-core`.

```sh
cd app/desktop
cargo run              # debug build, with a console for logs on Windows
cargo build --release  # target/release/harmony-ng-setup(.exe), no console window
```

### macOS

```sh
scripts/build-mac.sh                       # target/release/Harmony-NG Setup.app, signed ad hoc
scripts/build-mac.sh --into <folder>       # and copies it into a Harmony-NG folder
scripts/build-mac.sh --into <folder> --open
```

The app finds the Harmony-NG folder from inside its bundle (`Contents/MacOS` is searched up
from, as the `.exe` is on Windows), so it sits in the folder like `harmony-ng-setup.exe` does.
A downloaded app opened where it was unpacked is run by macOS from a random read-only copy (App
Translocation); `src/macos.rs` then asks the Security framework where the app really is and
names the folder to `hng-core` (`HARMONY_NG_FOLDER`, which also lets anyone name it outright).
The app logs the folder it found on stderr. On macOS it also has a menu bar: Quit (Command-Q)
and an Edit menu for the text fields. USB goes through the system HID API (`hidapi`), as on
Windows; no driver or permission prompt is needed.

The bundle is not notarized: on another Mac the first open needs right-click > Open. Signing
with a Developer ID and notarizing would remove that, and would be a step on the Apple
developer account. Checked on macOS 27 (Apple silicon): the bundle builds and launches, finds
its folder from a release folder and from the checkout, and `hng hub status --usb` answers "no
Hub found" with none plugged in. Not yet tried: a real Hub on USB from a Mac, and a translocated
copy (Gatekeeper refuses an unnotarized download without a person's click).

Settings for trying it and for pictures of it:

| Variable | Effect |
|---|---|
| `HNG_SIMULATE=1` | A made-up Hub in place of USB: stock firmware without Wi-Fi, joins any network but one with "5G" in its name |
| `HNG_DEMO=<state>` | With `HNG_SIMULATE=1` only: opens on `wifi` (the list of nearby 2.4 GHz networks after a second and a half), `wifi-pick` (a network picked in it), `wifi-pick-location` (Windows keeps the list from apps without location access), `wifi-filled`, `wifi-connecting`, `connect-none` (no Hub ever shows up), `wifi-failed`, `wifi-not-joined`, `wifi-joined`, `wifi-keep`, `install` (the old-setup question not answered yet), `install-fresh` ("Start fresh" picked), `install-running`, `install-switching` (the kernel being written), `install-kernel-incomplete` (the stop after a kernel write that may be incomplete), `install-deploying` (the deploy copying a file), `done` (the setup brought in, with buttons left out) or `done-fresh`; `install-run` begins the sample backup and waits for confirmation. `connect` opens the install's first step (no state opens the start screen; `start` too, and `start-unplugged` shows it with no Hub on USB). The update and the recovery: `update-hub`, `update`, `update-running`, `update-restarting` (the Hub restarting into its new system), `update-stopped` (a stop that is not urgent), `update-done`, `recover-hub`, `recover` (a setup backup chosen), `recover-firmware`, `recover-running`, `recover-done`. The plugin library: `plugins-hub`, `plugins-sign-in-off` (the offer to turn sign-in on), `plugins-turn-on-short` (a password too short), `plugins-sign-in`, `plugins`, `plugins-installing`, `plugins-no-room`, `plugins-installed` (the Matter pairing help). The remotes screen: `remotes-hub`, `remotes-sign-in`, `remotes`, `remotes-lit` (keys lit, two remotes glowing), `remotes-unpair` (the question on a remote's card), `remotes-ps3` (the Hub looking for a PS3 remote), `remotes-link-lost`, `remotes-empty`, and `remotes-live`, where the simulated remotes' keys light by themselves |
| `HNG_SCREENSHOT=1` | A real Hub's Wi-Fi name is drawn as "MyHomeWiFi" |

Use the Rust toolchain specified by the workflow for your platform. Windows builds need MSVC
and the Windows SDK. Mac builds need Xcode. The [Linux guide](linux/LINUX.md) covers the
USB rule and the two desktop packages.

### Local Mac validation

Extract the whole Setup archive. Keep the application alongside its Hub files
and remote helper. Run the following from the extracted folder.

```sh
bin="./Harmony-NG Setup.app/Contents/MacOS/harmony-ng-setup"
"$bin" --check-bundle
"$bin" --check-usb
```

The first command verifies the packaged payload and helper. The second counts
matching HID interfaces without opening a Hub or printing serial numbers.
If it reports zero, check whether System Information shows a Logitech USB
device with vendor 046d and product c129 or c132. A missing USB entry points
to the connection or USB mode. A USB entry with zero HID matches warrants
checking HID enumeration. Multiple matches stop Setup before opening a Hub.

Run `cargo test --locked walkthroughs -- --ignored` in `app/desktop` for the
two timed simulated walks. These never write to a Hub.
