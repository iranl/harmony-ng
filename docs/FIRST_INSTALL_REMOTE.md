# Harmony Touchscreen Remote - First Time Installation & Rooting Guide

This guide covers initial USB rooting and installation of the **Harmony-NG** custom firmware (`remote_ui`) on the Logitech Harmony touchscreen remotes, such as the Harmony Elite 950 (Models N-R0007 / N-R0010), the Harmony Ultimate and the Harmony Pro 2400 Remote (Skin 116).

> [!NOTE]
> **Harmony Pro 2400 Remote, Ultimate (Home) & Touch Compatibility**:
> Reverse engineering confirms the **Harmony Pro 2400 Remote** (Skin 116, firmware 10.0.215) belongs to the exact same hardware family (`hops`) as the Elite 950, sharing the same TI DaVinci ARM SoC, 240x320 RGB565 LCD (`/dev/fb0`), Synaptics ClearPad touch digitizer, keypad matrix, and CC2544 RF transceiver (Report `0x20`).
>
> On firmware 10.0.215, Dropbear SSH is **already enabled by default** in `/etc/init.d/rcS`. The Pro 2400 Remote, Harmony Ultimate (Home), and Harmony Touch are all supported by our tooling and custom firmware (untested on physical Pro 2400 hardware, try at own risk).
>
> Tested end to end on a **Harmony Ultimate (2013, skin 100, firmware 4.15.330)**: rooting, stock backup (see the warning in section 3), `remote_ui`, touch and RF pairing. Its differences from the Elite are listed under [Harmony Ultimate (2013)](#harmony-ultimate-2013).

---

## 1. Prerequisites & Getting the Files

### Hardware & Driver Requirements
- **Remote**: Logitech Harmony Elite 950 (Model N-R0007 / N-R0010), Harmony Pro 2400 Remote (Skin 116), Harmony Ultimate (2013, skin 100, tested), or Harmony Ultimate Home / Touch (*untested, try at own risk*).
- **Micro-USB Cable**: Connect directly to the remote's bottom port (NOT the charging cradle base).
- **Host PC**: Windows 10/11, macOS, or Linux.
- **USB network adapter with a static IP**: Windows needs the RNDIS driver; macOS and Linux need no driver. All need a static IP on the remote's subnet (see [`RNDIS_AND_NETWORK_SETUP.md`](RNDIS_AND_NETWORK_SETUP.md)).
- **Python 3.13 or newer**: Installed on host PC (standard library only; USB HID goes through `ctypes` and, on Linux, the USB device node `/dev/bus/usb/<bus>/<device>`). Ubuntu 24.04 and Debian 12 ship an older Python: there, install 3.13 from python.org or with `uv python install 3.13`.
- **Linux only**: the kernel binds no driver to Logitech's Harmony USB IDs (046D:C110-C14F are ignored on purpose), so there is no `/dev/hidraw*` node; the tools open the USB device node directly. They need read and write access to it: run them with `sudo`, or install the udev rule `tools/udev/60-harmony.rules` as [`FIRST_INSTALL_HUB.md`](FIRST_INSTALL_HUB.md) (Prerequisites, Linux) says; it covers the remote (`046d:c12b`) too. Without access the tools say that the device is on USB but may not be opened, and name the node.
- **OpenSSH client and `tar`**: `ssh`, `scp` and `ssh-keygen` in the PATH (the tools run these programs), and `tar`, which `deploy_remote.py` uses to pack the themes.

### Choose Your Installation Method

#### Option A: Release Bundle (Recommended — No Compilation)
1. Download `harmony-remote-v*.zip` (Windows) or `harmony-remote-v*.tar.gz` (Linux/macOS) from the [**Releases Page**](https://github.com/Harmony-NG/harmony-ng/releases).
2. Extract the archive into a folder on your PC.
3. Open a terminal in the extracted folder. All required binaries (`remote_ui`, `dropbearmulti_musl`, `b64dec_tiny`), scripts, and deployment tools are pre-packaged and ready to run.

#### Option B: From Git Repository (Developers)
```bash
git clone https://github.com/Harmony-NG/harmony-ng.git
cd harmony-ng

# Bootlin ARM toolchain (the one the release build uses), unpacked into build/toolchains/
mkdir -p build/toolchains
# download armv5-eabi--uclibc--stable-2026.08-1.tar.xz from https://toolchains.bootlin.com/ (armv5-eabi, uclibc, stable 2026.08-1)
tar -xJf armv5-eabi--uclibc--stable-2026.08-1.tar.xz -C build/toolchains/

# Compile ARM userspace binaries
./build/compile_all.sh remote
# BusyBox with tar, used for the remote backup (the release bundle ships it in bin/)
./build/build_busybox.sh arm
# The SSH programs deploy_remote.py installs as /data/dropbear, /data/dropbearkey and /data/scp
# (the release build makes the same copies; a git checkout has only dropbearmulti_musl)
for n in dropbear dropbearkey scp; do cp remote/bin/dropbearmulti_musl remote/bin/$n; done
```

Without these copies `deploy_remote.py` installs no `/data/dropbear` and says nothing. `remote_ui` starts SSH from that file when the USB cable is plugged in, so SSH then works only until the cable is unplugged once, and comes back only at a boot with USB connected.

### In one command: `install_remote.py`

`tools/install_remote.py` runs the tools of this guide one after the other, as the Hub's
`install_hub.py` does for the Hub, and skips what the remote already has:

```bash
python tools/install_remote.py
```

| Step | Tool | Section |
| :--- | :--- | :--- |
| Find the remote | USB HID, or its USB network (`192.168.2.1`) | [2](#2-automated-usb-hid-rooting--firmware-update) |
| USB network | Windows: the RNDIS driver (`tools/setup_remote_driver.ps1`, as administrator; on Windows on ARM Windows' own RNDIS driver, or the Device Manager steps), and a static address when the adapter has only a 169.254.x.x one or none; Linux and macOS: the command that sets it; a remote set up before #745: restart it with the cable plugged in | [RNDIS](RNDIS_AND_NETWORK_SETUP.md) |
| Open the remote | `setup_remote.py` (a stock remote only) | [2](#2-automated-usb-hid-rooting--firmware-update) |
| Back up the original files | `setup_remote.py`'s backup, checked (`setup_remote.py --backup` when missing) | [3](#3-stock-remote-backup-automatic) |
| Linux 6.18 system | `deploy_remote.py` for what the switch needs on the stock kernel, then `install_remote_kernel6.py`; the update on 6.18 | [8](#8-linux-618-kernel-screen-remotes-experimental) |
| Install Harmony-NG | `deploy_remote.py` | [4](#4-deploy-harmony-ng-firmware) |
| Check the remote | `remote_ui` runs and is the one of this release; whether the remote is paired with a Hub ([5](#5-rf-pairing-with-harmony-hub)) | |

It asks before the switch to the Linux 6.18 system (`--yes` answers it) and relays the tools' own
questions (the firmware update). Nothing more is written to a stock remote before its backup is
checked. With each new Harmony-NG release, run it again on every remote: it updates the system and the
interface. A remote that runs the release's 6.18 system already keeps it: no kernel write and no
restart (`--force` writes and restarts it all the same). For another remote, plug it in instead and
run it again. Options: `--key <file>`, `--skip-fw-check`, `--no-screen`, `--no-kernel6` (a remote
already on 6.18 keeps its system), `--force`,
`--verbose`. On Windows, when the remote's USB network has no driver, it offers to install it
(`tools/setup_remote_driver.ps1`, which Windows runs as administrator). On Windows on ARM (ARM64) the
bundled driver does not apply: the script binds Windows' own RNDIS driver (Remote NDIS Compatible
Device) instead, and when it cannot, the install stops with the Device Manager steps that do it by hand
([RNDIS](RNDIS_AND_NETWORK_SETUP.md#option-b-manual-device-manager-driver-selection)). A remote set up with an older
release (before the DHCP fix of #745) may give the computer no address once plugged in again, and
then does not answer: restart it with the USB cable plugged in, then run it again. A remote on its
original kernel gives no address either: when the remote's network adapter has only a self-assigned one
(169.254.x.x), or none at all, the tool sets a free `192.168.2.x/24` on that adapter alone (Windows asks for
administrator rights); on Linux and macOS it stops and names the command that does. When the remote
answers a ping but not SSH, restart it with the USB cable plugged in: the original kernel starts SSH
over USB only then. The sections below
say what each tool does, and how to run it alone.

### With the installer app

The Harmony-NG Installer app (`app/installer`) asks first what to install: a Hub found on the
network, a Hub over USB, or a remote (also for a Hub installed before); the Hub's done screen offers
**Install a remote** too. The cable screen says to plug in the remote with a USB data cable on its
bottom port, not the charging cradle, and to unplug the Hub when one is on USB (a Hub the app just
installed over USB, or one it sees there). **Install on this remote** runs `install_remote.py` in the
window, as for the Hub: the same steps with their progress, its questions, the debug log, and what to
do when a step fails. **Remote ready** gives the version of the remote's interface and whether the
remote is paired with the Hub (with how to pair it when not); **Another remote** goes back to the
cable screen for the next one. **Cancel** stops the install and every tool it runs at once, the
backup included, except while the Linux 6.18 system is written: the window then says so, asks
first, and stops once that part has ended (within a few minutes, the restart included). The
**Skip the backup** button stops a running backup, also when the USB link is slow (the window says so and
what to try: a port of the computer itself, not a hub, dock or monitor); unless a complete backup of this
remote is on the computer, the installer asks first, as there is then no way back, and the last screen
says so. The switch on the cable screen skips the backup from the start, with the same question.
**Diagnostics** checks the remote and the way to it without installing anything ([the installer
app](FIRST_INSTALL_HUB.md#the-installer-app)). The
prerequisites above (the network
adapter, the Linux udev rule, the SSH client) apply as they are.

---

## 2. Automated USB HID Rooting & Firmware Update

> [!IMPORTANT]
> **Up-to-Date Firmware Required**: Harmony-NG requires the latest official Logitech firmware (**v4.15.330** for Elite / Ultimate / 950). You do **not** need the proprietary Logitech desktop app or MyHarmony software. Our automated tooling checks, downloads, and flashes firmware directly over USB HID.

1. Connect the remote directly to your host PC via Micro-USB (bottom port).
2. Check USB connection and driver status at any time:
   ```bash
   # From repo root:
   python remote/setup_remote.py --check-usb

   # Or from extracted release zip (there the tool is tools/setup_remote.py, in every command of this guide):
   python tools/setup_remote.py --check-usb
   ```
3. Root the remote (step 1 installs no Harmony-NG program yet, so the backup of section 3 still sees the stock files):
   ```bash
   python remote/setup_remote.py --step 1
   ```
   Step 1 is not without changes: over USB HID it turns the remote's USB HID mode off for good (`/usr/bin/usbhid` is made non-executable), stops the stock UI, replaces `/etc/init.d/rcS.local` with a boot script that starts USB Ethernet and SSH, removes `/data/remote_ui`, and turns the stock watchdog off (`/etc/nowatchdog`). With the stock UI stopped, go on with section 4 to get a UI on the screen again.

   Running `python remote/setup_remote.py` without `--step` also works: in USB HID mode it runs step 1; when the remote is in USB Ethernet mode with the stock HTTP port open it runs step 2, which installs SSH, takes the backup (section 3) and then installs `remote_ui` at once (if the backup fails, for example because the PC has no ARM BusyBox, the install still continues); when SSH already answers it only prints the state and ends.

   Other options: `--key <file>` (the SSH private key; default: the newest `~/.ssh/harmony_owner_*` key, created as `harmony_owner_ed25519` when there is none), `--ssh-config` (see item 6 below), `--no-screen` (no-screen mode, for a remote with a broken screen), `--step 2` (only step 2; needs the stock HTTP port 8088 on `192.168.2.1`) and `--factory-reset` (reverts the remote through that stock HTTP port while it still answers, after you typed `FACTORY-RESET`; section 7 has the usual ways).

> [!TIP]
> **Windows 10 & 11 Automated Setup**: If Windows binds the remote as a serial COM port or fails to bind RNDIS after reboot, a run of `setup_remote.py` without `--step` prompts for Administrator elevation, right after it rebooted the remote out of USB HID mode, to install the included WHQL-signed RNDIS driver and configure `192.168.2.2/24` (no manual Device Manager or WSL2 needed). `--step 1` does not start the installer, and a run that finds the driver problem already at its start stops and asks for it. In those cases, or at any time, run the standalone installer yourself:
> ```powershell
> powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1
> ```

The tool automatically:
1. **Detects USB & Network State**: Checks whether the remote is connected in USB HID mode, USB Ethernet mode, missing Windows RNDIS driver (Code 28), or disconnected.
2. **Validates Windows Driver & Host Static IP**: Confirms the host network adapter has an address in `192.168.2.x`, and prints the command that sets `192.168.2.2/24` if not (PowerShell on Windows, `networksetup` on macOS, `ip` on Linux).
3. **Validates & Displays Firmware Version**: Queries `/sys/sysinfo` over USB HID and checks against official Logitech SUS servers. *(Failure to read firmware mode over USB HID safely halts execution).* If the remote is not on latest v4.15.330, it prompts:
   ```text
   [!] Remote firmware is 4.15.260, but latest official firmware is 4.15.330.
   [?] Download and install latest official firmware (4.15.330) first? (y/N):
   ```
   If confirmed, it downloads the bundle to `firmware/remote_<skin>_<version>.hfw2` (named after the skin the remote reports, for example `remote_111_4.15.330.hfw2`), flashes it cleanly via USB HID, waits for the reboot, and resumes rooting automatically. A remote that already runs 4.15.330 (the newest firmware Logitech published) is not checked with Logitech at all. If Logitech's update service cannot be reached (no network, or its servers, which stopped answering in December 2026), the tool names the newest version and asks `Continue without the firmware check? (Y/n)`; `n` stops before any change to the remote. *(Pass `--skip-fw-check` to skip the check, the prompt and the update; the start banner still shows the remote's skin and firmware version.)*
4. **Dynamic Execution**: If already in USB Ethernet mode with SSH active, it reports the remote as online and ends. With only the stock HTTP port open, it skips HID staging and runs step 2 (permanent SSH, backup, then `remote_ui`). Otherwise, it stages the self-extracting Dropbear payload to `/sys/dropbear`, arms `/tde/enable`, and reboots into multi-user mode.
5. **Post-Step Status**: Prints verified connection state upon completion.
6. **SSH config**: prints a `Host 192.168.2.1 harmony-remote` entry (user `root`, the tool's key) for your `~/.ssh/config` when that file does not name `192.168.2.1` yet. With `--ssh-config` it appends the entry itself, so `ssh harmony-remote` works. Without the entry, pass the key: `ssh -i ~/.ssh/harmony_owner_ed25519 root@192.168.2.1`.


> [!TIP]
> You can also check, download, or flash remote firmware and extract UI icons at any time with the standalone tool:
> ```bash
> # Check or flash firmware directly:
> python tools/harmony_firmware.py check
> python tools/harmony_firmware.py flash --target remote
>
> # Extract all 1,350 official icons directly from firmware bundle (no remote connection needed):
> python tools/harmony_firmware.py extract-icons --archive build/icons.tar.gz
> ```
> With only `--archive`, `extract-icons` takes the icons from a rooted remote's backup on this computer when there is one with the full set. Otherwise it needs 7-Zip (`7z` or `7zz` in the PATH) and downloads the remote firmware to `firmware/` when no bundle is there yet. The archive is for the Hub deploy, which looks for `build/icons.tar.gz` in a git checkout and for `icons.tar.gz` in the folder of the Hub release bundle (there: `--archive icons.tar.gz`).
> `flash` writes a bundle only when its intended skins list the skin the device reports over USB (a remote without a bundle of its own gets the remote bundle the tool picks for it); `--force` overrides that check.
> Certificates: queries and downloads always check certificates, with the system CA store first, then the `certifi` package when installed, then the CA file shipped with the tools (`config/cacert.pem` in a release bundle). `check-certs` says which one verifies Logitech's service; `install-certs` installs root certificates for Python (the python.org macOS installer, otherwise `pip install certifi`) and does nothing when the system store already works.

---

## 3. Stock Remote Backup (Automatic)

As soon as SSH is up, `setup_remote.py` saves `/data`, `/opt/luadraws` and `/etc` of the remote to `backups/remote/remote_backup_<timestamp>.tar`, before the Harmony-NG runtime is installed. The first backup is also kept as `backups/remote/golden_remote_backup.tar`, which later runs never overwrite. `--backup-dir <folder>` or `HNG_BACKUP_DIR` puts `remote/` in another folder, and tools installed outside a checkout or bundle use `$XDG_STATE_HOME/harmony-ng/backups` ([where the backups are](FIRST_INSTALL_HUB.md#3-stock-backup--recovery-safety)).

The stock BusyBox on the Elite, 950, Touch and Ultimate has no `tar`. The tool copies the project's own ARM BusyBox to `/tmp/busybox` (RAM) for the backup and removes it afterwards; nothing is written to flash. It looks for that BusyBox in `bin/` of the release bundle or in `remote/bin/` after `./build/build_busybox.sh arm`.

To make another backup of a rooted remote at any time:

```bash
python remote/setup_remote.py --backup
```

Pass `--no-backup` to skip the automatic backup during setup. No backup on the computer can be told
to be this remote's, so the tool asks first, also with `--yes` (`Go on without a backup? [y/N]`;
`--no-backup-without-rollback` answers it for a script): without it there is no way back to these
files. The backup is read into `remote_backup_<timestamp>.tar.partial` and named once checked, so a
stopped or cut backup leaves no file that looks like one. While it runs, `--skip-file <path>` lets
another program skip it: creating that file stops the transfer, deletes what was read and asks the
same question (the installer app's Skip button).

Before the backup, the tool checks the speed of the USB link (1 MB each way, at most 10 s). Below
250 KB/s it says so: plug the cable into a port of the computer itself, not a hub, dock or monitor,
or try another data cable. On a monitor's USB hub the backup ran at about 21 KB/s (12 minutes for
17 MB), straight into the computer at about 1 MB/s (18 s). `python tools/link_speed.py` measures the
link on its own (`--cipher-test` compares the SSH ciphers the remote offers, for measuring on real
hardware: the tools keep ssh's own choice).

> [!NOTE]
> Backups and restores use uncompressed tar archives (`.tar`, not `.tar.gz`). Embedded BusyBox on the device does not use gzip to avoid memory and CPU bottlenecks on flash.

Every rooted remote answers at `192.168.2.1`, each with its own SSH host key, and gets a new key when it is rooted again. The tools keep the keys of that address in a file of their own, `~/.ssh/harmony_ng_known_hosts_remotes` (next to the file of "SSH host keys" in `docs/FIRST_INSTALL_HUB.md`), and accept a changed key there: before their first connection they check the recorded key and, when the remote on the cable shows another one, replace it and say so (`The SSH host key of the device at 192.168.2.1 changed (usually a different remote, or the same one reinstalled).`). So several remotes, or a remote rooted again, need no `--reset-host-key` (it still works). The cable runs straight from this computer to the remote, so no other device can sit in between; every other address, the Hub's included, keeps the strict check. This assumes `192.168.2.1` is reachable only over the remote's cable: a remote tool run with no remote plugged in, on a network whose router has that address, may record the router's key the same way (the login then fails, and the next run with a remote replaces the key again). A `Host` entry that `setup_remote.py --ssh-config` writes for `ssh` by hand checks against the same file: after another remote, run any remote tool once before `ssh`.

---

## 4. Deploy Harmony-NG Firmware

Run the deployment script to push `remote_ui` (touch UI & framebuffer engine) to the remote:

```bash
# Cross-platform (Windows, Linux, macOS):
# From repo root:
python remote/deploy_remote.py --ip 192.168.2.1

# Or from extracted release zip:
python deploy_remote.py --ip 192.168.2.1
```

The script:
1. Checks that the remote is ready (its commands, a BusyBox with `tar` for the themes, and space on `/data`), and stops with what to do if not. `python remote/deploy_remote.py --check` runs only this check.
2. Copies `remote_ui` to `/data/remote_ui`, and with it `remote_sync`, BusyBox, the SSH programs (`dropbear`, `dropbearkey`, `scp`), the scripts and the themes. Only `remote_ui` and `remote_sync` are required: another file that is missing in `bin/` is left out without a message.
3. Installs safe startup persistence into `/etc/init.d/rcS.local`.
4. Disables the stock `luadraws` runtime to free `/dev/fb0` and `/dev/rfspi`, and deletes the stock `/data/resources/ActivityList.json`.
5. Starts `remote_ui` with immediate vector graphics rendering. It restarts `remote_ui` without a reboot; it reboots the remote only with `--reboot`, or when an old process still holds the hardware watchdog.

**A remote on the stock kernel (2.6.37).** This runtime is built for the Linux 6.18 system (64-bit time,
`bin/platform` is `v4-time64`): `remote_ui`, `remote_sync` and the build's BusyBox do not run on the stock
kernel. On such a remote `deploy_remote.py` (and step 2 of `setup_remote.py`) installs only the SSH
programs, the scripts and `busybox_stock` (static, for the stock kernel) as `/data/busybox`, and keeps
the stock programs as they are (instead of starting `remote_ui`): the stock UI starts at the next boot,
so restart the remote if it shows no UI. SSH over USB on such a remote starts only at a boot with the USB
cable connected, so restart it with the cable in before the switch. Then switch the remote with
`python tools/install_remote_kernel6.py` (section 8) and run `deploy_remote.py` again for `remote_ui`
(RF pairing in section 5 requires `remote_ui`).

**The platform mark `/data/platform`.** The platform of the installed `remote_ui` (`v4` or
`v4-time64`, the build's `bin/platform`). `deploy_remote.py` and `setup_remote.py` write it with
`remote_ui` (not when they install only the stock-kernel tools), and `remote_ui` writes it itself at
each start when it runs from `/data` (an RF update installs no mark of its own). At boot,
`init.sh` and `rcS.local` read it on the stock kernel: with `v4-time64`, or without an executable
`/data/remote_ui`, they keep the stock UI (a `v4-time64` `remote_ui` cannot run there). No file and
a `remote_ui` counts as a `remote_ui` that runs on the stock kernel (`v4`, from before the mark). A
factory reset (`factory_reset.sh`) removes it with the rest of the runtime.

Other options: `--key <file>` (the SSH private key; default: the file named by `$SSH_KEY`, else the newest `~/.ssh/harmony_owner_*` key), `--user`, `--no-sync` (does not ask for a full configuration sync from the Hub after the start) and `--no-screen` (no-screen mode, for a remote with a broken screen).

---

## 5. RF Pairing with Harmony Hub

1. On the remote, open **Settings** (the gear in the status bar) -> **SYSTEM** -> **RF Pairing & Link**.
2. Select **Start Pairing to Hub**.
3. In the Hub's web app (`http://<YOUR_HUB_IP>:8089`), open **Settings**, **Remotes** and click **Pair** on the card of slot 1 (or slot 2); in the legacy web UI (`/index.html`) open the RF remote page and click **Pair Slot 1** (or **Pair Slot 2**). The Hub keeps pairing open for 30 seconds.
4. Within 5 seconds, the Hub and remote exchange RF security tokens, the status badge turns green, and activities and button maps synchronize automatically over 2.4 GHz RF.

---

## 6. Battery Life & Power Optimization Settings

The custom `remote_ui` firmware includes power management settings to maximize battery life:

1. **Button Backlight Control**:
   - In **Settings** -> **DISPLAY** on the touch screen, tap **Button Backlight**:
     - `OFF`: Always keeps physical keypad LEDs off (maximum battery savings).
     - `ON`: Illuminates keypads whenever the screen is on (remote pickup or button press).
     - `NIGHT` (default): Lights the buttons only inside the night window set with **Night Starts** and **Night Ends** (Settings -> DISPLAY; default 22:00 to 07:00, one hour per tap); they stay off during the day.
2. **Deep Standby**:
   - Tap **Deep Standby** in Settings -> POWER: how long after the screen went dark the remote, on battery, suspends: `AT ONCE` (default, 2 seconds), `15m`, `30m`, `60m`, `120m`, `240m` or `NEVER`.
3. **Tilt / Pickup Wake**:
   - Tap **Tilt / Pickup Wake** in Settings -> POWER to turn waking by motion `ON` or `OFF`.

---

## 7. Factory Reset & Reverting to Stock Firmware

### Hardware Button Combination (Zero-SSH / Independent of Software)

To reset the remote to factory state without SSH or even if userland software is unresponsive:

1. **Press and hold simultaneously**:
   - The **`Menu`** button (physical key directly above the `CH+` button).
   - The **`Off`** button (power button at the top of the remote).
2. **Hold continuously for ~20 seconds**:
   - The screen will turn off, then reboot.
   - > [!IMPORTANT]
     > The graphic showing a remote with a circular arrow **flashes briefly first** before staying persistently on the screen. **You must keep holding both `Menu` and `Off` until the graphic stays permanently on the screen.** Do not release on the first flash.
3. **Release both buttons** once the circular arrow graphic remains steadily on the display.
4. The remote will wipe all user configurations and restore factory stock defaults.

### Software Stock Revert (Over SSH / USB Network)

To cleanly remove Harmony-NG software and restore stock Logitech binaries over SSH. Every way below, and Settings > Factory Reset on the remote, runs the same script, `remote/factory_reset.sh` (on the remote `/data/factory_reset.sh`). It deletes the remote's settings, the Hub's activity and device names stored on it, its logs and SSH access (authorized keys and host keys); the RF pairing with the Hub is kept by the radio chip, and the stock firmware's own data (`/data/resources`) stays. The hardware button combination above wipes everything.

```bash
# Using Python:
python tools/factory_reset.py --target remote --remote-ip 192.168.2.1

# Or using deployment script (from extracted release zip: python deploy_remote.py ...):
python remote/deploy_remote.py --ip 192.168.2.1 --factory-reset
```

Both ask for a typed word before they change anything: `tools/factory_reset.py` for `FACTORY-RESET`
(`--force` skips the question), `deploy_remote.py --factory-reset` for `RESET`.

Both stop the runtime, put back the stock boot script (the saved original, or a clean one), make
the stock programs executable again, remove the Harmony-NG files and links and reboot. SSH access
goes with them (the Dropbear files and the boot trigger `/etc/tdeenable`): to get it back, root
the remote again (section 2).

---

## 8. Linux 6.18 Kernel (Screen Remotes, Experimental)

The screen remotes (Elite 950, Ultimate, Ultimate Home / Touch, Pro 2400 remote) share one board
("Juniper", one stock kernel for all) and can run a Linux 6.18 kernel with its own small root file system instead of the stock
2.6.37 one. Tested on an Elite 950 only so far; the others run the same kernel. Harmony-NG (`/data`) stays as it is. The switch writes the `kernel` UBI volume,
writes the running stock kernel to `kernel2` (U-Boot starts `kernel2` when `kernel` is cut, so a
cut write still boots a working stock system; the original `kernel2`, an older stock build, is
only in the backup of the first run, so `--no-backup` loses it; a later run's backup has the
kept stock kernel in `kernel2`) and adds `kernel6/` to the data volume. The stock
system files stay untouched. Install a current Harmony-NG first (section 4): the tools use its `/data/busybox`,
and the installer refuses an older `/data/init.sh` (it could not finish a factory reset started on 6.18).

The release bundle (`harmony-remote-v*.zip`) has the built system in `kernel6/`: run
`python tools/install_remote_kernel6.py` from the unpacked bundle and skip the build.

Build (WSL or Linux):

```bash
bash build/build_busybox.sh arm                  # remote/bin/busybox (static, the rescue boot's)
LINK=shared bash build/build_busybox.sh arm      # the root file system's BusyBox (shared C library)
bash build/build_minimal_dropbear.sh arm         # the root file system's dropbear (shared C library)
HOST_TOOLS=$HOME/kbuild6/tools bash build/build_kernel6_remote.sh
HOST_TOOLS=$HOME/kbuild6/tools bash build/build_rootfs6_remote.sh
```

On a host without kmod, `HOST_DEPMOD=/path/to/depmod` names the `depmod` of the kernel build (default `/sbin/depmod`).

The root file system's SSH server (dropbear) takes **Ed25519 keys only** (no RSA or ECDSA). Root's
`authorized_keys` on the remote (`/home/root/.ssh/authorized_keys`) must hold an Ed25519 key before
the install: `install_remote_kernel6.py` checks this and stops, with what to do, when there is none.

Install or update, with the remote on USB (192.168.2.1):

```bash
python tools/install_remote_kernel6.py
```

On the stock kernel it first backs up every UBI volume to `backups/remote-<date>/` (about 120 MB),
then copies the files and writes the kernel. The backup is one SSH stream for all the volumes; it
takes 10 to 40 minutes, as the remote's own processor sets the pace (raw volume reads and the
encryption of the stream, 40 to 70 KB/s measured on a busy Elite), and its progress lines count
the bytes read of the total. It is named `remote-<date>.partial` until every volume is read and checked,
and deleted when it fails, is stopped or skipped, so a stopped backup never looks complete. The
backup is the only copy of the remote's original `kernel2`, which the switch replaces: when a
complete backup of this remote is on the computer already (a `remote-<date>/` folder whose `mfg`
image is this remote's factory data and not blank, whose kernel is the remote's stock kernel, with
every volume at the size the remote gives, and the MD5s of its `device.json` when it has one), the switch keeps that one and takes no new backup
(`--backup` takes one all the same). Without one, `--no-backup`, or a skip while the backup runs
(`--skip-file`), asks first, also with `--yes`; `--no-backup-without-rollback` answers it for a
script, and the end says that no backup exists. On 6.18 it updates
the kernel and root file system; when the remote runs these already (the `kernel` volume holds this
kernel, whose release runs, and the root file system that booted is this image) it says
`the 6.18 system is current` and neither writes the kernel nor restarts (`--force` does both all
the same). Ctrl+C stops it except while it writes `kernel2` and from the kernel write until the
remote is back: it waits for that part to end, then stops. During the first switch it holds the older UI off with
`kernel6/ui-upgrade-pending`: a 3.x UI uses stock-only power-supply paths and can mistake
USB for disconnected on 6.18, stopping USB networking and SSH. It waits until the remote is
back on 6.18. Run `python remote/deploy_remote.py` again to install the compatible UI and
release that hold (from a release bundle: `python deploy_remote.py`). A failed deployment
keeps the hold; a separately configured `kernel6/no-ui` marker is preserved. If the kernel write
fails, keep the remote plugged in and run it again (the backup of that run is found and kept; a
rerun's new backup takes the stock kernel kept on the remote, as the cut `kernel` volume cannot be
read). If the remote restarted first, it runs stock from `kernel2`: run the tool again from
there, or `rollback_remote_kernel6.py` to write the stock kernel back to `kernel` and stay on stock.

On 6.18, everything written to `/` goes to the overlay's writable layer,
`/mnt/data/kernel6/upper`, which an update keeps. A file put there for one image hides the same
path of every later image: a module copied by hand, or a script edited in place such as
`/etc/usb_gadget.sh`. Before the restart, the update compares that layer with the new image.
It removes the layer's `lib/modules/<release>/` of the new kernel, whole, and prints each file
that was in it. That folder holds modules and `depmod` output from another kernel build, or
deletions and an emptied folder that hide the image's modules: the new kernel refuses an old
module or finds none, and then the screen or another driver does not come up. Every other file
there that hides a file of the new image is listed, with the command that removes it
(`ssh root@192.168.2.1 'rm <path> && reboot'`) once the remote is back. Files the remote's own
programs write there (`/etc/TZ`, `/etc/nowatchdog`, `/etc/init.d/rcS.local`) and deletions
(overlay whiteouts) elsewhere are left alone. `--keep-upper` removes nothing and lists that
folder too.

Back to the stock kernel:

```bash
python tools/rollback_remote_kernel6.py --backup backups/remote-<date>
# without a backup: the stock kernel kept on the remote (kernel6/stock.uImage), or kernel2
python tools/rollback_remote_kernel6.py
python tools/rollback_remote_kernel6.py --kernel2
```

Add `--remove-files` to delete `kernel6/` from the data volume once the stock system is back.

If `remote_ui` needs to be held off on Linux 6.18 (for example, to keep USB and SSH up while debugging a UI or driver issue), create `/kernel6/no-ui` on the stock system before switching (or `/mnt/data/kernel6/no-ui` on 6.18) and remove it once done. Without `remote_ui`, holding the **Off** (power) button for 8 seconds restarts the 6.18 system (`harmony_msp430`).

A remote on the `v4-time64` Harmony-NG programs (64-bit time, which the stock kernel cannot run)
first gets the v4 programs back (`remote_ui`, `remote_sync`, `busybox`), so it keeps Harmony-NG and
SSH on the stock kernel. The previous `remote_ui` an RF update kept (`/data/remote_ui.bak`, a
`v4-time64` build there) is removed, so `init.sh` never falls back to a program the stock kernel
cannot run. The tool downloads the v4 remote bundle kept in the GitHub release `stock-remote`
(the one of 4.0.0 beta3, the last v4 release: from the final 4.0.0 the releases are `v4-time64`)
and checks it against that release's `sha256sums.txt`. Without internet, pass a v4 remote bundle:
`--runtime harmony-remote-v4.x.y.tar.gz` (or its unpacked folder).

### U-Boot-NG: USB recovery without a serial cable (experimental)

On a remote that runs the 6.18 system, `--uboot-ng` installs U-Boot-NG, a current U-Boot with
USB fastboot recovery and the Harmony-NG logo:

```bash
BOARDS=remote bash build/build_uboot_ng.sh       # build/output/uboot_ng/u-boot-ng-remote.uImage
python tools/install_remote_kernel6.py --uboot-ng
```

The stock U-Boot is never replaced, and the boot area of the NAND is never written: the stock
U-Boot starts U-Boot-NG from the `kernel` UBI volume as if it were its kernel, and U-Boot-NG starts
the 6.18 kernel from a new volume, `linux`. The space comes from the stock `cache` volume, which the
6.18 system uses only to hand a factory reset to the stock system (`build/kernel6_remote/layout.sh`):

| Volume | Stock | Under U-Boot-NG |
|---|---|---|
| `kernel` | stock or 6.18 kernel (2.1 MB) | U-Boot-NG |
| `kernel2` | fallback kernel (2.1 MB) | the stock kernel, as before |
| `root` | stock root file system, 31.5 MB (its squashfs uses 11.4 MB) | 11.4 MB: down to what the squashfs uses |
| `data` | 52.7 MB (a 45 MB file system) | 99.5 MB: all the space freed below, formatted anew (a 93 MB file system) |
| `mfg`, `log` | | unchanged |
| `cache` | 35.7 MB | 4.8 MB |
| `linux` | | the 6.18 kernel (2.9 MB) |
| `ngboot` | | 124 KB: the 6.18 system's request for fastboot |
| free | none | none (UBI keeps a few blocks as spares for bad ones) |

The tool first makes the new volumes (the 6.18 kernel in `kernel` still starts if it is cut there),
writes the 6.18 kernel to `linux`, then U-Boot-NG to `kernel`, restarts and checks that U-Boot-NG
started the system. At each start under U-Boot-NG, the 6.18 system shrinks the stock `root` volume to the
blocks its squashfs uses (`layout.sh shrinkroot`, before anything mounts it): the stock image is not
changed, so the stock system, Menu + Off and the stock images the 6.18 system shows work as before.

Then the data volume takes all that space, for remote apps and plugins. A mounted UBIFS volume does
not change size, and this one is the 6.18 system's root, so the tool first copies all its files to
`backups/remote-data/<remote>-<time>.tar` (checked file by file) and restarts the remote. There
`/kernel6/init` copies what starts the system (`kernel6/`, the SSH keys) to RAM, moves its root
there, and `layout.sh growdata` grows the volume, formats it anew (UBIFS format 4 with LZO, which the
stock kernel mounts) and puts those files back. The tool then puts all the files back, checks them,
writes the kernel and the root file system image again and restarts. A run cut in between puts the
files back first the next time (`kernel6/restore.pending` names the copy, which must be on that
computer). `--keep-data-size` leaves the volume as it is. What the remote did is in
`kernel6/growdata.log`, a rescue start's reason in `kernel6/rescue.log`. Should the remote not come back,
`fastboot flash data` writes the volume from that copy: an image made with
`mkfs.ubifs -r <the copy unpacked as root> -m 2048 -e 126976 -c 784 -x lzo` (mtd-utils). U-Boot-NG
takes one raw image of at most 23 MB (`max-download-size`, 0x1700000) and refuses a sparse one, which
the fastboot client makes of a larger image. For more files, make the image of what starts the system
(`kernel6/`, the SSH keys, an empty `dev/`) and put the rest back over SSH from the copy once the remote runs.

A cut U-Boot-NG write makes the stock U-Boot start the stock kernel in
`kernel2`: the stock system, with USB network and SSH. Run the tool from there without
`--uboot-ng`, then again with it. Updates afterwards write the 6.18 kernel to `linux`.

U-Boot-NG waits for fastboot over USB (an orange band at the bottom of the screen) when **OK + Mute**
are held while the remote starts (until the band shows), after `sh /mnt/data/kernel6/layout.sh fastboot` and
a restart (once: the request is cleared), or when `linux` holds no kernel it can start. The request
goes through the `ngboot` volume. `fastboot flash <volume> <image>` writes a UBI volume
(`fastboot flash linux harmony-remote.uImage`), `fastboot reboot` restarts.

**Repair with the installer app.** For a remote in fastboot, *A Hub that no longer starts* → Repair
also works: the app recognises the remote (U-Boot-NG answers the product `harmony-remote`), writes
the 6.18 kernel of the release (`remote/kernel6/harmony-remote.uImage` in the installer bundle) to
`linux`, restarts it and waits for its system. Its settings and root file system, on the data
volume, stay.

The way back to stock (`rollback_remote_kernel6.py`, **Menu + Off**, the factory reset in
Settings) keeps U-Boot-NG, and with it USB recovery: the stock kernel replaces the 6.18 kernel in
`linux`, U-Boot-NG starts it from there, `root` grows back to its stock size first (`layout.sh growroot`;
when something still has it open it stays small, which the stock system runs on all the same), and
`cache` grows back for the stock system (as large as
the free space allows, empty). Once the data volume took the free space, `root` stays small and the
cache stays at 4.8 MB. `install_remote_kernel6.py` sees U-Boot-NG from the stock
system too, so the switch back to 6.18 writes `linux` again and leaves U-Boot-NG in place.

---


## Appendix: Flash Storage Architecture & Memory Footprint

> [!NOTE]
> Provided for reference. The Elite remote features generous NAND capacity and flash wear is not an issue.

The Harmony Elite features a **128 MB NAND Flash** with 64 MB mobile DDR RAM:

| Partition | Mount Point | Filesystem | Total Size | Available Space | Notes |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `nand0,0` | `/` (root) | SquashFS | 16.0 MB | 0 KB (Read-Only) | Kernel 2.6.37 and base rootfs. |
| `nand0,1` | `/data` | JFFS2/UBIFS | 64.0 MB | **~32 MB Free** | Generous writable partition. |
| `nand0,2` | `/opt` | SquashFS/JFFS2 | 32.0 MB | ~8 MB Free | Stock Lua UI (`luadraws`) and HBUS binaries. |

- `remote_ui` binary: **~718 KB**
- Total Harmony-NG footprint on `/data`: **< 3 MB** out of 32 MB free space.

### Harmony Ultimate (2013)

Observed on a Harmony Ultimate (hostname `juniper`, skin 100, firmware 4.15.330, kernel 2.6.37, armv5tejl). There are no separate `/data` and `/opt` partitions: the root filesystem is a unionfs with a writable UBIFS layer over a read-only SquashFS image, plus a separate `/cache` UBIFS volume.

```text
rootfs / rootfs rw
ubi0:cache /cache ubifs rw
/dev/mtdblock6 /mnt/root squashfs ro
ubi0:data /mnt/data ubifs rw
none / unionfs rw,dirs=/mnt/data=rw:/mnt/root=ro
```

`/data`, `/opt` and `/etc` are directories in that union, and everything written to them lands in the `ubi0:data` layer. The hardware factory reset (Menu + Off) wipes that layer: after a reset `/data/resources` and `/etc/tdeenable` are gone and the remote boots the stock firmware again.

Other differences from the Elite 950:

- **Skin 100.** Logitech's update service has no firmware entry for it; `setup_remote.py` looks up the remote firmware under skin 111 (the 4.15.330 remote bundle lists skin 100 among its intended devices).
- **Touch controller.** The Synaptics ClearPad TM2176-003 reports `ABS_X` 0-782 and `ABS_Y` 0-1009 instead of screen pixels; `remote_ui` scales these to the 240x320 screen.
- **Capacitive keys.** The star and home touch keys send `KEY_FAVORITES` (364) and `KEY_HOME` (102), like the Elite's capacitive buttons. The star opens **ACTIVITIES**. Home defaults to **DEVICES** in Harmony-NG and **ACTIVITIES** in Original. Choose the destination for the current interface in **Settings → Touch → Home key**. One touch can register as 2 or 3 presses.
- **No `tar`, `find` or `dd`** in the stock BusyBox (the same as on a stock Elite); `setup_remote.py` stages the project's own BusyBox in RAM for its backup, see section 3.
