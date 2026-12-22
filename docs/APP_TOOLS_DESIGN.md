# Harmony-NG app: install and device tools (design draft)

Version 0.1, 2026-12-02. Starting draft for roadmap tasks 5.17 (the Rust library for the device tools, with its command-line tool) and 5.13 (desktop app), open to revision and contributions. Discussion: see the link at the end.

This is the first part of the unified app decided in discussion #314 (Svelte 5 UI, Tauri 2 shell, one Rust core library for everything that talks to devices). We start with the tools, not the screens: installing Harmony-NG is where users struggle most today.

## 1. Why

Putting Harmony-NG on a Hub today means, for a user:

- installing Python 3.13 and, on Linux, a udev rule or `sudo`; on Windows, OpenSSH and the right `ssh-agent` setup;
- running several scripts in the right order (`tools/root_hub_usb.py`, then `tools/install_kernel6.py`, which runs `build/deploy_hub.py`), each with its own options, from a release bundle or a checkout;
- understanding SSH keys, file permissions (`chmod 600` on a key under WSL), and what to do when a step stops halfway;
- for a remote, a second chain (`remote/setup_remote.py`, `remote/deploy_remote.py`), plus a USB network driver on Windows.

Most support questions (issues #6, #241, #354 and Discord) are about this chain, not about Harmony-NG itself. The goal of this work: **one app, one window, a guided install that cannot leave a device half done without saying how to recover.**

## 2. Goals and non-goals

Goals:

1. A desktop app for Windows, macOS and Linux that roots a stock Hub, installs Harmony-NG 4.x, updates it, and recovers it, with no Python, no external `ssh`/`scp`, and no command line.
2. The same for the touchscreen remotes (Elite, Ultimate, 950, Touch, ...), as the second step.
3. Every device operation in one Rust library (`hng-core`), also built as a command-line tool (`hng`) for CI, power users and tests.
4. Each step checks its preconditions, records what it did, can be resumed after an interruption, and has a documented way back.
5. Nothing personal leaves the computer: logs and reports carry no Wi-Fi password, no key, no token.

Non-goals for this part:

- The day-to-day remote control and configuration screens (roadmap 5.10 to 5.12): they come later, in the same app, on top of the same library.
- Mobile: Android and iOS get the control app later; rooting needs USB and stays on the desktop.
- Replacing the web UI on the Hub: the app opens it once the install is done.

## 3. What exists today

| Tool | Lines | What it does | Becomes |
|---|---:|---|---|
| `tools/harmony_hid.py` | 1,646 | USB HID transport (Windows HID API, macOS IOKit, Linux hidraw, and usbfs where the kernel hides the Harmony range) and the stock HID protocol: commands, file write/read, Wi-Fi provisioning, sysinfo, reboot | `hng-core::usb` |
| `tools/root_hub_usb.py` | 705 | Roots a stock Hub: firmware check, Wi-Fi over USB, LAN reachability check, stages a self-extracting Dropbear payload over HID, arms the boot trigger, reboots, waits for SSH, takes the stock backup | `hng-core::hub::root` |
| `tools/set_wifi_usb.py` | 214 | Wi-Fi status and provisioning over USB | `hng-core::hub::wifi` |
| `tools/harmony_firmware.py` | 1,105 | Queries Logitech's update service, downloads and flashes stock firmware over HID | `hng-core::stock_fw` |
| `tools/backup_hub.py`, `tools/restore_stock.py` | 416, 578 | Backup over SSH (BusyBox staged in `/tmp`), restore to stock | `hng-core::hub::backup` |
| `tools/install_kernel6.py`, `tools/rollback_kernel6.py` | 724, 212 | Switch to or update Linux 6.18: partition backups, staging, kernel and root image writes, compare before writing, rollback | `hng-core::hub::system` |
| `build/deploy_hub.py` | 1,251 | Deploys the Harmony-NG files over SSH: compare, upload what changed, restart | `hng-core::hub::deploy` |
| `tools/usb_state.py`, `tools/factory_reset.py`, `tools/ssh_hostkeys.py` | 623, 314, 262 | USB state helpers, factory reset, host key handling | spread over the modules above |
| `remote/setup_remote.py`, `remote/deploy_remote.py` | 1,210, 517 | Remote: HID unlock, USB network, Dropbear, runtime deploy with the watchdog kept fed | `hng-core::remote` |

About 10,000 lines. They work, and they are the reference: each Rust module is ported from its tool and tested against the same cases before the tool is retired.

## 4. Architecture

```
 +--------------------------------------------------------------+
 |  Harmony-NG app (Tauri 2 + Svelte 5)                         |
 |  install wizard, update, recovery; later the full app        |
 +--------------------------------------------------------------+
            | Tauri commands and events (progress, prompts)
 +--------------------------------------------------------------+
 |  hng-core (Rust library)                                     |
 |  usb       HID transport, stock HID protocol                 |
 |  ssh       SSH client (Ed25519), file transfer, known hosts  |
 |  release   download, signature check, offline bundles        |
 |  steps     step engine: preconditions, journal, resume,      |
 |            rollback, dry run, redacted logs                  |
 |  hub       root, wifi, backup, system (6.18), deploy, status |
 |  remote    unlock, usbnet, root, deploy                      |
 |  stock_fw  Logitech firmware query and flash                 |
 +--------------------------------------------------------------+
            |                                  |
     hng (CLI, same library)            tests: fake Hub, fake
                                        remote, protocol fixtures
```

- **One library, two front ends.** The app and the CLI call the same functions. The CLI exists from the first milestone, so every step can be tested and scripted before any screen exists.
- **No external programs.** No `ssh`, `scp`, `tar` or Python on the user's computer. The library carries what it needs (see 6).
- **Progress and prompts are events.** A step reports progress and asks questions (Wi-Fi password, "update the stock firmware first?") through a small interface; the app shows them as screens, the CLI as prompts or flags.

## 5. Device access per platform

| | Windows | macOS | Linux |
|---|---|---|---|
| Hub and remote USB HID (046D:C129, C12B, C132) | Windows HID API, no driver | IOKit HID, no driver | The kernel ignores the Harmony HID range (`hid_ignore()`), so no hidraw node: usbfs directly (as `harmony_hid.py` does since #242), with a udev rule the app installs once through `pkexec` |
| Remote USB network after the unlock (192.168.2.1) | RNDIS driver: the app installs it (as upstream's Windows driver script does today) | No RNDIS driver in macOS. The remote's gadget may also offer CDC-ECM, which macOS supports: **to verify** before we promise remote support on macOS | Built into the kernel |
| Hub over the LAN | plain sockets | plain sockets, plus the local network permission (`Info.plist`) | plain sockets |
| Hub discovery | mDNS `_harmony-ng._tcp` (crate `mdns-sd`), stock port 8088 scan as a fallback for a stock Hub | same | same |

The library talks HID through the `hidapi` crate where the operating system exposes the device, and through its own usbfs code on Linux when it does not. The stock HID protocol (frames, file transfer, the commands the Hub's stock USB service answers) is ported from `harmony_hid.py` with its tests.

The contract of the device modules (the USB transport, the device steps of M1, M2, M3 and M5, their errors and exit codes, the USB diagnosis and the fake devices for CI) is section 7 of `docs/APP_TOOLS_CONTRACTS.md`.

## 6. SSH, files and releases

- **SSH client:** `russh` (pure Rust): Ed25519 keys, works with the Hub's and remote's Dropbear. Dropbear has no SFTP server, so files go over plain `exec` channels (`cat > file`, then `md5sum` by default and `sha256sum` on request, the way the Python tools already work with BusyBox; `docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 9), never `scp` from the system.
- **Keys:** the app makes one Ed25519 key per device (step `ssh_key`, `docs/APP_TOOLS_CONTRACTS.md` M2.6), kept in the app's data folder with the operating system's protection (Keychain, DPAPI, file mode 600), or uses a key the user points to. Host keys are pinned per device, by unit id: the first access records the key after its login, under the unit id the device reports; the factory reset path replaces it over the USB cable; any other new or changed key stops with exit code 16 until the user confirms its fingerprint (`host_key_confirm`). A key is never replaced silently (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 5).
- **Releases:** the app downloads the release assets from GitHub (or a mirror, as the update source setting allows), and checks them before use: the SHA-256 list and the Ed25519 signature of the release manifest with the project's release key (the same key the Hub's own updater trusts). An offline bundle (a release zip on disk) works the same way, for Hubs without internet during the install.
- **Archives:** `tar` and `flate2` crates for bundles and backups.

## 7. The step engine

Every operation is a list of steps. A step has:

1. **Preconditions** it checks before doing anything (device model and skin, firmware version, free space, Wi-Fi up, LAN reachable, battery for a remote, a backup present).
2. **An action**, with progress.
3. **A check** that it worked (read back, compare, the device answers as expected).
4. **A journal entry** written before and after: what it was about to change, and what it changed. The journal lives in the app's data folder, per device.
5. **A way back**, when the step changes the device: restore from the backup taken earlier in the same run, or a documented manual recovery when no automatic one exists.

Rules:

- No step that writes to flash runs before the backup step of the same flow has completed and been verified.
- After an interruption (cable out, app closed, power cut), the next start reads the journal, checks the device's real state, and offers to continue or to roll back. It never repeats a step blindly.
- A dry run walks the steps with every write replaced by a report.
- The embedded rules of the project hold in the library: one process on the Hub's radio device, `kill -9` only, no `head`/`tail`/`grep -E` on the devices, the remote's watchdog kept fed during a deploy.
- Logs are redacted at the source: Wi-Fi password, keys and tokens never reach a log line. A "report a problem" button collects the journal and logs into one file the user can attach to an issue.

The engine's contract (the step API, the journal, resume, the events and the redaction) is in `docs/APP_TOOLS_CONTRACTS.md`.

## 8. Flows

### 8.1 Install on a stock Hub

1. **Connect:** the user plugs the Hub into the computer with a micro-USB cable; the app finds it and reads its state (skin, stock firmware version, Wi-Fi status).
2. **Stock firmware:** when a newer Logitech firmware exists for that skin, offer to install it first (optional).
3. **Wi-Fi:** when the Hub is not on Wi-Fi, ask for the network and password and provision it over USB; check that the Hub is then reachable from this computer on the LAN (stop here when not: AP isolation, another subnet).
4. **Key:** create or choose the SSH key.
5. **Root:** stage the Dropbear payload over USB, arm the boot trigger, restart, wait for SSH and check that it is the restarted Hub (uptime), not the old system.
6. **Backup:** the stock backup over SSH (stock files and partitions), kept on the computer and checked.
7. **Install Harmony-NG:** the signed release, the switch to Linux 6.18 (partition backups, staging, kernel write), the restart, then the deploy.
8. **Check:** services running, web UI answering, version as expected; open the web UI.

### 8.2 Update a Harmony-NG Hub

Over the LAN: compare what the Hub runs with the chosen release, back up the configuration, apply what changed (kernel and root image only when they differ, as `install_kernel6.py` does), restart, check.

### 8.3 Recovery

- A Hub that boots but misbehaves: restore the configuration backup, or reinstall the release.
- A Hub on the wrong system: roll back to the partition backup (`rollback_kernel6.py`).
- Back to stock: restore the stock backup (`restore_stock.py`).
- Each with the journal of the failed run as the starting point.

### 8.4 Remote (second step)

Connect over USB, HID unlock, USB network (with the Windows driver), Dropbear, backup, runtime deploy with the watchdog kept fed, pairing with the Hub over RF. The remote tools have more hardware traps (watchdog, battery, suspend); they come after the Hub flow is solid.

## 9. App screens (first version)

- **Start:** "Install on a new Hub", "Update a Hub", "Install on a remote" (later), "Recover".
- **Install wizard:** one screen per step of 8.1, each with what it will do, a progress bar, and a plain result. A step that needs the user (plug the cable, enter the Wi-Fi password) says so and waits.
- **Done:** the Hub's address, a button to open its web UI, where the backups are.
- **Log and report:** the redacted log of the run, and the report file.

The look follows `docs/UI_DESIGN.md` (palette, type, components), so the tools and the later full app are one app.

## 10. Command-line tool

```
hng hub discover [--wait <seconds>]
hng hub status [--usb | --ip <addr>]
hng hub wifi --ssid <name>                  (asks the password)
hng hub root [--no-firmware-check]
hng hub backup <ip>
hng hub install <ip> [--release <ver> | --bundle <zip>] [--dry-run]
hng hub rollback <ip> --backup <dir>
hng hub restore-stock <ip> --backup <file>
hng remote ...                              (second step)
hng release verify [<bundle> | --release <ver> | --channel <channel>]
```

The output is plain text by default and JSON with `--json`, for scripts and CI. Errors go to stderr, as plain text or as one JSON object with `--json`, and the process exit code carries the outcome: 0 success, 2 invalid arguments, 3 not implemented yet, 4 I/O failure, 5 output serialization failure, and 6 to 11 reserved for the device flows (no Hub found, no permission on the USB device, device busy, precondition failed, verification failed, interrupted with a resume). `kind` and `exit_code` are the stable fields of the JSON error; `message` is for people and new fields may appear. A panic exits 101: a bug in the tool, not a device result.

## 11. Tests

- **Unit tests** of the protocol code against recorded frames (the fixtures the Python tests use today).
- **Fake devices:** a fake Hub (HID side and SSH side) and a fake remote, as the Python host tests already use, so every flow runs in CI on all three systems without hardware.
- **Parity:** while both exist, the Rust step and the Python tool run against the same fake device and must leave it in the same state.
- **Hardware:** before a module replaces its Python tool, it runs on real devices: a Hub on stock firmware (our spare Hub, put back to stock with `restore_stock.py`), a Hub on Harmony-NG 4.x, an Elite remote; on Windows, macOS and Linux. Each PR lists what ran where.

## 12. Packaging and signing

Starting at no cost:

- **Windows:** an installer signed through the SignPath Foundation (free for open-source projects).
- **macOS:** unsigned builds at first, with a short guide to open them; notarization when the project has an Apple developer account.
- **Linux:** AppImage and a `.deb`.
- Built by CI for every release, with the same SHA-256 list and signature as the firmware.

## 13. Where the code lives

An `app/` folder in this repository, so the tools always match the firmware they install: the Rust workspace `app/Cargo.toml` with `app/core` (`hng-core`) and `app/cli` (`hng`), and the web UI in `app/ui`. The Tauri shell for the desktop and the phones has its own repository, `Harmony-NG/harmony-ng-tauri`, and builds on tagged versions of `app/ui` and `hng-core` (discussion #314, `docs/APP_RELEASES.md`). Each part has its own CI job that runs only when it changes (`app-rust.yml` today, `app-ui.yml` with the web UI), as the host tools job does.

## 14. Milestones

| | Content | Done when |
|---|---|---|
| M0 | Workspace (`hng-core` and `hng`), CI building the CLI on Windows, macOS and Linux | Builds are green on the three systems |
| M1 | USB HID in `hng-core`; `hng hub status --usb` | Reads a real Hub's state over USB on all three systems (the step users fail at most today) |
| M2 | Wi-Fi over USB, root, stock backup | Roots our stock test Hub end to end from each system |
| M3 | Releases (download, verify), the 6.18 install, deploy, update | A stock Hub reaches Harmony-NG 4.x through the CLI alone |
| M4 | The desktop app (Tauri shell and web UI, in `Harmony-NG/harmony-ng-tauri`) and the install wizard in it | A first-time user installs a Hub with the app and nothing else |
| M5 | Remote flows | A stock Elite gets Harmony-NG through the app |

Each Python tool is retired only after its Rust replacement passed on hardware, and the docs (`FIRST_INSTALL_HUB.md`, `FIRST_INSTALL_REMOTE.md`) switch to the app at the same time.

## 15. Open questions

1. ~~Same repository (`app/`) or a separate one?~~ Settled: `hng-core`, `hng` and `app/ui` in `app/` in this repository; the Tauri shell in `Harmony-NG/harmony-ng-tauri` (section 13, discussion #314).
2. Should the app also offer the stock firmware update (step 8.1.2), or leave stock firmware alone unless the root needs it?
3. macOS and the remote: does the remote's USB gadget offer CDC-ECM? If not, remote installs on macOS wait, or go through a Linux helper.
4. ~~Key storage: one key per computer, or one per device?~~ Settled: one per device (section 6).
5. Who builds what: the Rust core and the tools need people who can test on hardware; the wizard screens are a good place for UI contributors.
