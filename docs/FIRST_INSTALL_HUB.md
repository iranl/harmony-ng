# Harmony Hub - First Time Installation & Setup Guide

This guide walks you through rooting and installing **Harmony-NG** (`hub_daemon`) on a stock Logitech Harmony Hub (Standard Model O-R0004 or Harmony Pro 2400).

## The installer app

The simplest way. Each release has the installer app, one download per system on the [**Releases Page**](https://github.com/Harmony-NG/harmony-ng/releases):

| System | Download |
| :--- | :--- |
| Windows 10 and 11 (x64) | `harmony-ng-installer-v<version>-windows-x64.zip` |
| macOS, Apple silicon | `harmony-ng-installer-v<version>-macos-arm64.zip` |
| macOS, Intel | `harmony-ng-installer-v<version>-macos-x64.zip` |
| Linux (x64) | `harmony-ng-installer-v<version>-linux-x64.tar.gz` |

Unpack it and open the app. It brings what the tools need: Python 3.13, 7-Zip (for the Logitech icons of the deploy) and, in the Windows archive, the OpenSSH client (Microsoft's Win32-OpenSSH, a build it publishes as Preview; used only when Windows has none), with the Hub and remote files of the release; each in its own folder with its licence and a `SOURCE.txt`. Nothing is installed on the computer. It runs `tools/install_hub.py` (see [One command](#one-command)) and shows its steps, its questions and a debug log.

What it still needs from the computer:

- the hardware of section 1 (USB data cable, the Hub on your network);
- macOS and Linux: the OpenSSH client (`ssh`, `scp`, `ssh-keygen`), part of both systems;
- Internet access, to download the Logitech firmware the icons and a firmware update come from;
- Linux: FUSE 2 for the AppImage, and the udev rule for USB, which needs root once (below);
- Windows, remotes only: the USB network driver (`remote/drivers/windows/rndis/` in the archive, installed by `remote/tools/setup_remote_driver.ps1`), which needs administrator rights once.

The app is not signed, so the system asks once before it opens it:

- **Windows**: unpack the zip first (**Extract All**), then open `Harmony-NG-Installer.exe` in the unpacked folder. When SmartScreen says "Windows protected your PC", click **More info**, then **Run anyway**. The window needs the WebView2 runtime, part of Windows 11 and of an up-to-date Windows 10.
- **macOS**: double-click the zip to unpack it. The first time, Control-click (or right-click) **Harmony-NG Installer**, choose **Open**, then **Open** again. When macOS only offers **Done** or **Move to Trash** (macOS 15 and newer): click **Done**, open **System Settings**, **Privacy & Security**, click **Open Anyway** under the message about Harmony-NG Installer and confirm. Everything is inside the app: it can be moved, to **Applications** for example.
- **Linux**: `tar -xzf harmony-ng-installer-v<version>-linux-x64.tar.gz`, then start `Harmony-NG-Installer.AppImage` in the unpacked folder (from the file manager or a terminal). For USB, install the udev rule once (in `tools/udev/` of that folder, see section 1): `sudo cp tools/udev/60-harmony.rules /etc/udev/rules.d/`, `sudo udevadm control --reload`, then connect the Hub again. An AppImage needs FUSE 2 (package `libfuse2`, `libfuse2t64` on Ubuntu 24.04); without it, start it with `./Harmony-NG-Installer.AppImage --appimage-extract-and-run`.

On Windows and Linux the app finds its files beside it: keep it in the unpacked folder. On macOS it runs a copy of them in `~/Library/Application Support/org.harmony-ng.installer` (an app opened from a download may be read-only), where the icon archive and firmware downloads are written; a new version replaces that copy.

**Backups.** The stock backup (the only way back to the Logitech firmware) and the other backups do not stay in the download: they go to `~/.local/state/harmony-ng/backups` in your home folder (`C:\Users\<you>\.local\state\harmony-ng\backups` on Windows; `$XDG_STATE_HOME/harmony-ng/backups` when that is set), the same folder for every download and version. Keep that folder; the command-line tools of the archive use it too (`--backup-dir` or `HNG_BACKUP_DIR` choose another). The release bundles for the command line keep `backups/` beside `tools/` as before.

**Something does not work?** **Diagnostics** (at the bottom of the start screen, and on the screen of a failed install) checks this computer and the Hub and remote it reaches, without installing anything: the OpenSSH client and key, what is on USB and its network address, the Hubs on the network, the SSH login, kernel and version, free space, the speed of the link, and the Hub's update channel and plugins. **Export report** saves these results with the debug log and the log of the last install, to attach to an issue. It has no password, but names your Hubs and their network addresses. On the command line: `python tools/diagnose.py`.

**Skip the backup** (off) starts the install without the stock backup: only for a Hub whose original firmware you already saved. The installer asks before it goes on without one, and the last screen then says that there is no way back.

The command line below stays the reference: the same script, with all its options.

## One command

With the prerequisites of section 1 in place, `tools/install_hub.py` runs the whole install from the release bundle or the repository:

```bash
python tools/install_hub.py                          # offers the Hubs on the network, else asks how it is connected
python tools/install_hub.py --discover               # lists the Hubs on the network and changes nothing
python tools/install_hub.py --wifi-ssid "YourNetwork"  # sets the Hub's Wi-Fi over USB; asks for the password
python tools/install_hub.py --method lan --hub-ip <YOUR_HUB_IP>   # Pro 2400, or a Hub USB does not see
```

It runs the tools of the manual steps below, one after the other: `root_hub_usb.py` (or `root_hub_lan.py <ip> --no-shell`), which roots the Hub and takes the stock backup; `--backup-only` when that backup is missing; `install_kernel6.py <ip> --no-deploy --yes` after it asks whether the Hub is on battery-backed power; `deploy_hub.py <ip> --skip-kernel-check`; then it checks that `hub_daemon` runs and that the web UI answers on port 8089, and prints its address.

- Nothing more is written to the Hub until a stock backup taken in this run opens as a tar with entries. When there is none, it stops. A Hub rooted earlier keeps the stock backup taken then, and a Hub that already runs Harmony-NG 3.x is no longer stock: no new backup is taken (a warning says when the folder has none).
- Without `--hub-ip` or `--method` it first looks for the Hubs on the network for about 2 seconds (`tools/hub_discovery.py`): a Hub on Harmony-NG answers mDNS (`_harmony-ng._tcp`, unless `mdns_enabled` is off), a stock Hub answers SSDP and its local API on port 8088. Each one found is offered before USB and the network: a Harmony-NG Hub is updated over the network (the answer offered when it is the only Hub that answered), a stock Hub is installed at its address (USB or the network is asked next). A Harmony-NG Hub where root does not log in over SSH (another computer installed it, with its own key) stops with a hint, as the root tools would refuse it. Both answer only on the computer's own network: a Hub behind a router, on another VLAN, or out of reach behind a VPN that takes the default route, is not found; give its `--hub-ip`. The app shows the same list on its start screen.
- Run it again after any stop, with the `--hub-ip` the hint names: a Hub that answers over SSH is inspected, and the steps it has done (Wi-Fi, root, stock backup, an unchanged 6.18 system) are skipped. The deploy runs again: it only uploads what changed, but it restarts the services.
- A Hub on USB that already runs Harmony-NG is not rooted again: the install reaches it over SSH on its USB network, `192.168.7.1` (the Linux 6.18 system: the computer sets up a USB network adapter, CDC NCM, and gets `192.168.7.2` from the Hub), else at the Wi-Fi address it reports over USB (Harmony-NG 3.x). When root does not log in yet, it sends your SSH key over USB (`set_wifi_usb.py --ssh-key`), which the Hub takes only when it has none. Then it goes on as for a Hub that answers over SSH.
- A changed SSH host key stops it until you answer; `--yes` does not answer that question.
- The Wi-Fi password is only asked (or read from the GUI's answer), never taken from the command line.
- Other options: `--key <file>` (the SSH private key), `--no-kernel6` (keeps the 6.18 system of a Hub that runs it; refused on a stock Hub, which needs it), `--start-fresh` (a second-hand Hub: the deploy leaves the previous owner's Logitech setup out, see "A second-hand Hub" below), `--uboot-ng` (opt-in, the "Also install USB recovery" switch of the app: the 6.18 step also installs U-Boot-NG, the USB fastboot recovery bootloader, so a Hub that no longer starts can be repaired over USB without a serial cable; Harmony Hub only, refused on a Pro 2400), `--skip-fw-check` (no Logitech firmware check in the USB root step), `--yes` (answers yes to the battery question, keeps the Hub's Wi-Fi and, with `--json`, builds the icon archive; the firmware update question is still asked), `--verbose` (prints its SSH commands, HTTP requests and the Hub's answers to stderr) and `--json` (events for a graphical installer, [docs/INSTALL_HUB_EVENTS.md](INSTALL_HUB_EVENTS.md); the tools' questions, the firmware update included, become its prompts).

The sections below are the same install step by step.

---

## 1. Prerequisites & Getting the Files

### Hardware & Network Requirements
- **Harmony Hub**: Standard Hub (Model O-R0004, USB `046D:C129`) or Harmony Pro 2400 (PoE/RJ45 Ethernet; Micro-USB port is power-only with no USB data).
- **Micro-USB Cable**: Data-capable cable (not charge-only) for Standard Hub.
- **Host PC**: Windows 10/11, macOS, or Linux.
- **Python 3.13 or newer**: Installed on host PC (no external libraries needed; uses standard library). Not needed for [the installer app](#the-installer-app), which brings its own. Ubuntu 24.04 and Debian 12 ship an older Python: there, install 3.13 from python.org or with `uv python install 3.13`.
- **OpenSSH client**: `ssh`, `scp` and `ssh-keygen` in the PATH. The tools run these programs.
- **7-Zip** (`7z` or `7zz` in the PATH): only for the icon archive of the deploy (section 4).
- **Linux only**: the kernel binds no driver to Logitech's Harmony USB IDs (046D:C110-C14F are ignored on purpose), so there is no `/dev/hidraw*` node; the tools open the USB device node `/dev/bus/usb/<bus>/<device>` directly. No package is needed, only read and write access to that node: run the USB tools with `sudo`, or install the udev rule [`tools/udev/60-harmony.rules`](../tools/udev/60-harmony.rules) (in the checkout and in `tools/udev/` of both release bundles): `sudo cp tools/udev/60-harmony.rules /etc/udev/rules.d/`, run `sudo udevadm control --reload` and connect the device again. A distribution package can install the same file in `/usr/lib/udev/rules.d/`. Its rule gives the user logged in at the desktop access:
  ```
  SUBSYSTEM=="usb", ATTR{idVendor}=="046d", ATTR{idProduct}=="c129|c12b|c132", TAG+="uaccess"
  SUBSYSTEM=="usb", ATTR{idVendor}=="18d1", ATTR{idProduct}=="4ee0", TAG+="uaccess"
  ```
  The second line is the Hub in USB recovery (U-Boot-NG in fastboot), for `hng fastboot` and the app.
  Without a desktop login (e.g. over SSH), on Debian or Ubuntu, use this line instead and add your user to `plugdev` (`sudo usermod -aG plugdev $USER`, then log in again). Do not add `GROUP="plugdev"` where that group does not exist: newer systemd then ignores the whole line.
  ```
  SUBSYSTEM=="usb", ATTR{idVendor}=="046d", ATTR{idProduct}=="c129|c12b|c132", MODE="0660", GROUP="plugdev"
  SUBSYSTEM=="usb", ATTR{idVendor}=="18d1", ATTR{idProduct}=="4ee0", MODE="0660", GROUP="plugdev"
  ```
  Without access the tools say that the device is on USB but may not be opened, and name the node.
- **Local Network**: 2.4 GHz 802.11b/g/n Wi-Fi, or direct RJ45 Ethernet cable (Pro 2400).

> [!NOTE]
> When switching from another custom project such as Melodious or the original harmony-hub-control you should factory reset the device before proceeding. Otherwise you might run into issues rooting or deploying Harmony-NG. Make sure you have a backup before factory resetting.

### Choose Your Installation Method

#### Option A: Release Bundle (Recommended — No Compilation)
The installer app's archive ([above](#the-installer-app)) holds these files too (on macOS inside the app, in `Contents/Resources/harmony-ng`), with a Python in `python/`. For the command line:
1. Download the latest `harmony-hub-v*.zip` (Windows) or `harmony-hub-v*.tar.gz` (Linux/macOS) from the [**Releases Page**](https://github.com/Harmony-NG/harmony-ng/releases).
2. Extract the archive into a folder on your computer.
3. Open a terminal (PowerShell or Bash) in the extracted directory. All required binaries, scripts, modules, and deployment tools are pre-packaged and ready to run.

#### Option B: From Git Repository (Developers)
```bash
git clone https://github.com/Harmony-NG/harmony-ng.git
cd harmony-ng

# 0. Bootlin MIPS toolchain (the one the release build uses), unpacked into build/toolchains/
mkdir -p build/toolchains
# download mips32--uclibc--stable-2026.08-1.tar.xz from https://toolchains.bootlin.com/ (mips32, uclibc, stable 2026.08-1)
tar -xJf mips32--uclibc--stable-2026.08-1.tar.xz -C build/toolchains/

# 1. Compile MIPS userspace binaries (no target = "all"; the "hub" target leaves out
#    hub_btstack, and the deploy then installs no Bluetooth daemon). Fetches BTstack with git.
./build/compile_all.sh

# 2. Build the web app (app/ui) and the legacy web UI (android-app/) into payload/www. Installs
#    the npm packages when they are missing (deploy_hub.py runs the same build again itself, so
#    npm is needed in any case; the web app needs Node ^22.22.2, ^24.15.0 or >=26)
python3 build/build_webui.py
```

> [!NOTE]
> The automatic stock backup in `tools/root_hub_usb.py` needs a MIPS BusyBox with `tar` (the stock one has none). The release bundle ships it as `tools/bin/busybox`; a git checkout does not, so build it first with `TOOLCHAIN_VER=2017.05 LINK=static ./build/build_busybox.sh mips` (output: `payload/bin/busybox_stock`), otherwise the root tool cannot take the backup. The stock 2.6.31 kernel needs this 2017.05 build (32-bit time): `LINK=static` alone builds the Linux 6.18 rescue BusyBox (`payload/bin/busybox`), whose `tar` cannot read a file there. The tools try the BusyBox on the Hub before they use it, and say when it does not run.

---

## 2. Automated USB HID Rooting & Firmware Update

> [!IMPORTANT]
> **Up-to-Date Firmware Required**: Harmony-NG requires the latest official Logitech firmware (**v4.15.600** for standard Hub, or **v10.0.230** for Harmony Pro 2400). You do **not** need the proprietary Logitech desktop app or MyHarmony software. Our automated tooling checks, downloads, and flashes firmware directly over USB HID.

If your Hub is running stock firmware with SSH disabled, use this one-time automated USB HID rooting procedure.

### Step 2.1: Connect Hub via Micro-USB (Standard Hub)
1. Connect the Standard Harmony Hub (`046D:C129`) directly to your host PC using a standard Micro-USB data cable.
2. The Hub powers on and enumerates on USB as `046D:C129`.

> [!NOTE]
> **Harmony Pro 2400**: The Pro 2400's Micro-USB port is power-only (no USB HID/data). Use [**Step 2.3, Harmony Pro 2400 (Ethernet)**](#harmony-pro-2400-ethernet) below instead of `root_hub_usb.py`.

### Step 2.2: Run Automated USB Root Tool
Run the all-in-one root tool:

```bash
# If your Hub is already connected to your local network (Wi-Fi or Pro 2400 WiFi/Ethernet):
python tools/root_hub_usb.py --hub-ip <YOUR_HUB_IP>

# If your Hub is factory-reset or needs Wi-Fi credentials configured:
python tools/root_hub_usb.py --wifi-ssid "YourNetworkName"   # asks for the Wi-Fi password
```

> [!NOTE]
> **Hub never detected on USB?** If `root_hub_usb.py` reports "Harmony Hub not detected on USB" on every cable and PC (some Standard Hubs never enumerate over USB), root it over the network instead — see **Step 2.3: LAN Rooting**.

The tool automatically:
1. Detects the Harmony Hub on USB HID (`046D:C129` or `046D:C132`).
2. **Checks Firmware Version**: Queries `/sys/sysinfo` over USB HID and checks against the official Logitech SUS update servers (v4.15.600 for standard Hub Skin 97, v10.0.230 for Pro 2400 Skin 115). If the Hub is not running latest firmware, it prompts:
   ```text
   [!] Hub firmware is 4.15.250, but latest official firmware is 4.15.600.
   [?] Download and install latest official firmware (4.15.600) first? (y/N):
   ```
   If confirmed, it downloads the official firmware, flashes it cleanly via USB HID, waits for the reboot, and resumes rooting automatically. A Hub that already runs the newest version (4.15.600, on skin 97 and on the Creemore Hub, skin 106) is not checked with Logitech at all. If Logitech's update service cannot be reached (no network, or its servers, which stopped answering in December 2026), the tool names the newest version and asks `Continue without the firmware check? (Y/n)`; `n` stops before any change to the Hub. *(Pass `--skip-fw-check` to bypass).*
3. Configures Wi-Fi credentials over USB HID if `--wifi-ssid` is supplied.
4. Stages the self-extracting MIPS Dropbear payload to `/sys/dropbear`.
5. Arms the persistent boot trigger `/tde/enable` -> `/etc/tdeenable`.
6. Sends reboot signal to `/sys/reboot`.
7. Hub restarts with Dropbear SSH permanently enabled on port 22 on your local network, for key logins when an Ed25519 key is present in `authorized_keys` (if no Ed25519 key is present, Harmony-NG falls back to the factory Hub `unitid` password). A Hub rooted before this change gets key-only SSH from the first boot after harmony-ng is deployed; the server that already runs keeps its options until then.
8. **Automatically backs up stock partitions**: Streams the entire `/cache` and `/data` partitions to `backups/stock_hub_backup_<timestamp>.tar` and `backups/stock_hub_backup_latest.tar`, and on the first run also `backups/golden_hub_backup.tar` (uncompressed tar; no gzip is used to avoid memory/CPU exhaustion and BusyBox compression incompatibilities on embedded MIPS).

What the root step changes on the Hub besides SSH: it empties the root password in `/etc/passwd` and turns the stock watchdog daemon off (`/etc/nowatchdog`). The backup of step 8 is a tar of the `/cache` and `/data` directories, taken after these changes, and `/etc` and `/usr`, which live on the same flash as `/data`, are not in it: it is a copy of the stock `/cache` and `/data` contents, not an image of the whole Hub.

> [!TIP]
> You can also check, download, or flash Hub firmware at any time with the standalone tool:
> ```bash
> python tools/harmony_firmware.py check
> python tools/harmony_firmware.py flash --target hub
> ```
> `flash` writes a bundle only when its intended skins list the skin the device reports over USB (a remote without a bundle of its own gets the remote bundle the tool picks for it); `--force` overrides that check.
> Other subcommands and options: `check --all-skins` (every known skin), `download` (`--target hub|remote`, `--skin <id>`, `--out-dir <folder>`, `--extract-ezhex`), and for `flash`: `--firmware <file.hfw2>`, `--dry-run` (checks the bundle, writes nothing) and `--yes` (no confirmation question). Downloads go to the `firmware/` folder next to `tools/`.
> Certificates: queries and downloads always check certificates, with the system CA store first, then the `certifi` package when installed, then the CA file shipped with the tools (`config/cacert.pem` in a release bundle). `check-certs` says which one verifies Logitech's service; `install-certs` installs root certificates for Python (the python.org macOS installer, otherwise `pip install certifi`) and does nothing when the system store already works.

What `tools/root_hub_usb.py` needs, and when it stops:
- It reads the Hub's Wi-Fi state over USB. When the Hub is not connected, it asks for the SSID and the password, and stops without rooting if the Hub is not connected 40 seconds later. A Hub that reports itself connected but gives no address over USB (seen right after plugging it in) is asked again for up to 10 seconds, also after the Wi-Fi settings were sent; when it still gives none, the tool tries the address of `--hub-ip`, and takes it only when a Hub answers there (see below): that address did not come from the Hub and can be out of date.
- It stops without rooting when the PC cannot reach the Hub's address on port 8088 or 22, so the PC and the Hub must be on the same network. When the Hub does not answer at its address, the tool scans the local /24 networks for hosts with port 8088 or 22 open and takes only one that answers as a stock Hub on 8088: a JSON answer of the Hub's local API (the tool waits up to 6 seconds for it, and asks the Hub directly, without any proxy set on the PC). The Hub on USB runs the stock firmware, so it answers there; a host with only port 22 open is skipped, Dropbear included. Other devices are skipped this way: a TP-Link Omada controller serves its web page on 8088, OpenWrt routers and Hubs that run Harmony-NG answer only on 22. The Hub's own address is scanned with the rest when it did not answer the first connects (a Hub busy on USB can be slow to accept). When two or more Hubs answer, on either port, the tool takes none and asks for the address of the Hub on USB with `--hub-ip`. A `--hub-ip` that answers is taken only when it answers as a stock Hub. `restore_stock.py` finds the Hub's address the same way.
- The stock backup of step 8 is taken only when SSH answers within 60 seconds after the reboot. If the tool prints a timeout instead, no backup was taken.
- When the stock backup was not made (no SSH after the reboot, no known LAN address, or no BusyBox that runs on the Hub), the tool ends with a warning. With `--no-reboot` no backup is taken either: the tool says to run `--backup-only` after the reboot. Fix the cause, then take only the backup, without rooting again: `python tools/root_hub_usb.py --backup-only --hub-ip <ip>` (or `python tools/root_hub_lan.py <ip> --backup-only`). Do this before deploying anything: `--backup-only` refuses a Hub that is no longer stock (Harmony-NG in `/data`, or the Linux 6.18 system), and then prints no warning, since running it again cannot help. When the check itself does not complete, nothing is saved and running `--backup-only` again is right. It logs in with the key the Hub was rooted with (`--pubkey`, or the owner key in `~/.ssh`) and never creates a new one. When `backups/stock_hub_backup_latest.tar` is already there it is kept, and the tool prints the new archive's name for `restore_stock.py --backup <file>`. `tools/backup_hub.py` is no substitute: it saves a few configuration paths, not `/cache` and `/data` whole, so `restore_stock.py` cannot bring back the stock state from it.

Other options of `tools/root_hub_usb.py`: `--pubkey <file.pub>` (authorize this key, an Ed25519 key only: the Hub's SSH server takes no RSA or ECDSA key; default: the newest `~/.ssh/harmony_owner_*.pub`, created as `harmony_owner_ed25519` when there is none), `--wifi-pass <password>` or the environment variable `HARMONY_WIFI_PASS` (instead of the password prompt), `--wifi-enc` (default `WPA2-PSK`; `NONE` or `OPEN` for a network without a password), `--wifi-only` (set up Wi-Fi and reboot, without SSH), `--no-reboot`, `--no-backup` and `--backup-only` (with `--hub-ip`: only the stock backup of a Hub rooted earlier). `--no-backup` of `root_hub_usb.py` and `root_hub_lan.py` asks first (`Go on without a backup? [y/N]`): the stock backup is the only way back to Logitech's firmware, and no backup on the computer can be told to be this Hub's. Answer `y` when you keep one of this Hub already; `--no-backup-without-rollback` answers it for a script. `tools/install_hub.py --no-backup` passes it on, and its result then says that no stock backup exists.

### Step 2.3: LAN Rooting (Harmony Pro 2400, or a Standard Hub that will not enumerate on USB)
Root the Hub over the network with `tools/root_hub_lan.py` (in the release bundle beside `root_hub_usb.py` from the first release after v4.0.0 beta-3 on; with an older bundle, download [`root_hub_lan.py`](../tools/root_hub_lan.py) from `main` into its `tools/` folder) instead of USB HID. This is the **only** path for the Harmony Pro 2400 (no USB data port, read-only SquashFS `/`), and a working **fallback for a Standard Hub** whose Micro-USB port never enumerates on your PC (no device in Device Manager, no connect sound, and `root_hub_usb.py` reports "Harmony Hub not detected on USB" even with a known-good data cable — see [issue #458](https://github.com/Harmony-NG/harmony-ng/issues/458)).

> [!IMPORTANT]
> **The LAN tool needs an unprovisioned Hub.** The local root path it uses is only permitted while the Hub has no cloud account bound (factory-reset state). On both models the sequence below reaches that state; do **not** complete Logitech cloud login.

#### Harmony Pro 2400 (Ethernet)

1. **Factory reset** the Pro 2400 (clears cloud auth so the local `setup.firmware?packageremove` path is permitted).
2. **Connect Ethernet**: Plug the Pro 2400 into your network via RJ45/PoE so `eth1` obtains an IP address.
3. **Run the LAN root tool**:
   ```bash
   python tools/root_hub_lan.py <YOUR_HUB_IP>
   ```
   What `tools/root_hub_lan.py` does, needs, and leaves:
   - Requires the Hub's IP (argument or prompt) and reachability on port `5222` or `8088`.
   - If the Hub is unprovisioned and `5222` is closed, provisions offline `mode=2` over HTTP `8088`, sets `enableXMPP=1` (left enabled until Harmony-NG replaces stock `luaworks`), or falls back to HTTP `8088` POST.
   - Stages Dropbear directly under `/data/dropbear` (without needing `/etc/tdeenable` when `/` is read-only), waits up to 45 s for port `22`, backs up `/cache` and `/data` unless `--no-backup` (the summary says whether the stock backup was made), and opens an interactive root shell unless `--no-shell`.
   - On read-only `/` hardware (Pro 2400), SSH is **session-only** until you deploy Harmony-NG (`deploy_hub.py` or `install_kernel6.py`); do not reboot before deploying.
   - Options: `--pubkey`, `--dropbear-binary`, `--xmpp-port`, `--hbus-port`, `--domain`, `--chunk-size`, `--no-backup`, `--backup-only` (only the stock backup of a Hub rooted earlier), `--no-shell`, `--dry-run`, `--reset-host-key`.

> [!NOTE]
> **Harmony Pro 2400 (Supported & Tested)**: The Pro 2400 has no USB data port (power-only Micro-USB) and is rooted over LAN (`Step 2.3`). Both stock-kernel Harmony-NG 3.x and Linux 6.18 / v4.0.0 (with `tag_ar9331.ko` / `CONFIG_NET_DSA_AR9331`) are supported.
>
> **Field notes from live Pro 2400 Ethernet installs:**
> - **Front light during the first Linux 6.18 boot:** off while the system is written to flash, then red and green taking turns slowly until Harmony-NG is deployed and starts up ([HUB_LED.md](HUB_LED.md)).
> - **Temporary DHCP lease change:** On the first boot into bare Linux 6.18 (before Harmony-NG deploys), the Hub may pick up a different IPv4 address on Ethernet (e.g. `.128` → `.127`) and revert to its previous lease once Harmony-NG starts. Check your router's DHCP client list if the original IP does not answer; setting a router DHCP reservation keeps the address stable across reboots.
> - **Root lasts until the next restart:** on a stock Pro 2400, `root_hub_lan.py` root access does not survive a restart. If the Pro restarts or loses power before Linux 6.18 and Harmony-NG are installed, run `root_hub_lan.py` again.

#### Standard Hub over Wi-Fi (USB will not enumerate)

A Standard Hub has no Ethernet, so it must first join your Wi-Fi, and the LAN tool needs it unprovisioned. Use the official Logitech Harmony app only to put the Hub on Wi-Fi, then stop before it binds a cloud account (confirmed working on a Standard Hub in [issue #458](https://github.com/Harmony-NG/harmony-ng/issues/458)):

1. **Factory reset** the Hub as in [Hardware Factory Reset](#hardware-factory-reset-zero-disassembly-method). This clears any cloud account and returns it to the unprovisioned state the LAN tool needs.
2. **Join Wi-Fi with the Logitech Harmony app**: in the phone app, choose **Set up a new hub**. Let it discover the Hub and join it to your 2.4 GHz Wi-Fi. When the app moves on to **sign in with your Logitech account**, it will hang (the MyHarmony cloud is EOL) — **quit the app here**. Do not log in. The Hub is now on your Wi-Fi but still unprovisioned.
3. **Find the Hub's IP** from your router's client list (or the app's device screen before you quit).
4. **Run the LAN root tool** against that address:
   ```bash
   python tools/root_hub_lan.py <YOUR_HUB_IP>
   ```
   It provisions offline (`mode=2`), enables XMPP, stages Dropbear and takes the stock backup, the same as for the Pro 2400 above. Look at its summary: without a `Persistence:` line, SSH survives a restart. With that line (`SESSION-ONLY` or `NOT VERIFIED`), do not restart the Hub before the kernel install ([section 4](#the-linux-618-hub-system)), as on the Pro 2400. Continue with **Step 2.4**.

> [!TIP]
> Try `root_hub_usb.py` (Step 2.2) first — it checks and updates firmware and is the tested path for Standard Hubs. Fall back to the LAN tool only when the Hub never appears on USB on any cable or PC.

### Step 2.4: Verify SSH Access
Test SSH connectivity over your local network:
```bash
ssh -i ~/.ssh/harmony_owner_ed25519 root@<YOUR_HUB_IP>
# Output: Linux HarmonyHub 2.6.31.14 ...
exit
```

---

## 3. Stock Backup & Recovery Safety

When rooting via `tools/root_hub_usb.py`, a backup of your Hub's `/cache` and `/data` directories is automatically saved to:
```text
backups/stock_hub_backup_<timestamp>.tar
backups/stock_hub_backup_latest.tar
```

`backups/` is the folder in the checkout or release bundle the tools run from. Every tool that writes or reads backups takes `--backup-dir <folder>` to use another folder, and the `HNG_BACKUP_DIR` environment variable does the same for every run; `--backup-dir` comes first and is handed on to the tools a tool runs (`factory_reset.py` runs `restore_stock.py`). Tools installed outside a checkout or bundle, for example by a distribution package, keep their backups in `$XDG_STATE_HOME/harmony-ng/backups` (`~/.local/state/harmony-ng/backups` when `XDG_STATE_HOME` is not set), a folder only your account can open. When the backups are kept outside the checkout or bundle, a `backups/<name>` path from this guide that is not in the current folder is looked up in that folder.

When `backups/golden_hub_backup.tar` does not exist yet, the root tool also copies the archive to that name; later runs never replace it. Every rooting run replaces `stock_hub_backup_latest.tar` (`--backup-only` keeps an existing one): after a factory reset and a new rooting it holds the reset Hub, and the backup with your stock configuration is the dated file (or the golden one).

> [!NOTE]
> **No gzip compression**: Backups and restores use uncompressed tar archives (`.tar`, not `.tar.gz`). The embedded BusyBox on the Hub has limited RAM and flash bandwidth; omitting gzip avoids CPU exhaustion and out-of-memory kernel panics during tar extraction.

The backup that `tools/backup_hub.py` makes (also before every `deploy_hub.py` run) holds `/data/harmony` (devices, activities, button maps, Bluetooth keys, certificates), the stock `/data/resources`, the Wi-Fi configuration, the SSH host keys and the saved stock boot script. The files are named after the Hub (its Wi-Fi MAC), so several Hubs can share one `backups/` folder: `golden_hub_backup_<hub>.tar` is the first backup of each Hub and is never replaced (a `golden_hub_backup.tar` in the same folder is kept as the golden backup, and no new one is made next to it: older versions of the tool wrote that file, and `tools/root_hub_usb.py` still writes it, so a Hub rooted from this folder gets no `golden_hub_backup_<hub>.tar`), and of the `hub_backup_<hub>_<time>.tar` files the newest five are kept, plus the newest of each of the eight weeks before them. `deploy_hub.py` makes such a backup before every deployment and stops without changing the Hub when it cannot make one (`--no-backup` skips it; a `--webui-only` run makes none). To put such an archive back on the Hub, name it: `python tools/restore_stock.py --hub-ip <YOUR_HUB_IP> --backup backups/hub_backup_<hub>_<time>.tar` (without `--backup` the tool takes the stock backup; with `--hub-ip` it uses SSH when the Hub answers there, without the USB step). The tool empties `/cache` first and these archives hold no `/cache`, so run `deploy_hub.py` again afterwards.

You can also run manual backups at any time:
```bash
# Cross-platform (Windows, Linux, macOS):
python tools/backup_hub.py <YOUR_HUB_IP>
```

Options: `--key <file>` (the SSH private key), `--user`, `--backup-dir <folder>` (instead of `backups/`) and `--dry-run` (shows what it would save). Always give the Hub's address: without one the tool tries `192.168.1.1`.

The golden backup holds no `/data/harmony`. Neither kind is a stock image: to return to stock, use the root backup above (`backups/stock_hub_backup_*.tar`) with `python tools/restore_stock.py`.

---

## 4. Deploy Harmony-NG Firmware

> [!CAUTION]
> **Battery-Backed Power Required for Kernel Installation & Updates**: Only run `tools/install_kernel6.py` (whether switching from stock or updating an existing 6.18 Hub) when the Hub is powered from a **battery-backed device** (such as a power bank or a laptop). Disconnecting or losing power while the kernel is written to flash or during the first reboot can **soft-brick** the Hub and require serial UART recovery ([docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md](OFFLINE_UNBRICK_AND_ROOT_GUIDE.md)).

A Hub that still runs the stock firmware (a freshly rooted Hub, or a Hub on Harmony-NG 3) first
switches to the Linux 6.18 system with `python tools/install_kernel6.py <YOUR_HUB_IP>` (see
[The Linux 6.18 Hub system](#the-linux-618-hub-system) below); the tool runs the deployment
itself at the end. `deploy_hub.py` refuses a Hub on the stock kernel: its binaries need the 6.18
system and do not start there.

On a Hub that runs the 6.18 system, the deployment script pushes `hub_daemon`, the web app, the legacy web UI and the
scripts:

```bash
# Cross-platform (Windows, Linux, macOS):
# From repo root:
python build/deploy_hub.py <YOUR_HUB_IP>

# Or from extracted release zip:
python deploy_hub.py <YOUR_HUB_IP>
```

While an update or the restart after it runs on the Hub, the script deploys nothing and says so: run it again when that has ended.

Add `--dry-run` (or `-n`) to see what a deployment would change without changing anything: it reads the Hub's checksums, lists the files it would upload or purge and the steps it would run (backup, service stop, restart or reboot), and leaves the Hub and the local tree as they are. It does not build the web UI; from the repository it compares the files already in `payload/www`.

Other options: `--icon-archive` (uploads the full Logitech icon archive and keeps it on the Hub; without it the Hub keeps only the stock icons in use, as single files, and removes the archive), `--no-icons` (no question about building `icons.tar.gz`, so no build from a remote's backup or a `.hfw2` on this computer and no download of Logitech's remote firmware; Hub icons are left as they are, and an existing `icons.tar.gz` is still deployed), `--key <file>` or `-k` (the SSH private key; default: the file named by `$SSH_KEY`, else the newest `~/.ssh/harmony_owner_*` key), `--user`, `--ui legacy|new` (the web UI a git checkout builds for `/index.html`: `android-app/`, the default, or `frontend/`; the web app at `/app/` is built and deployed with either), `--webui-only` (uploads only the web UI: no backup, no service stop or restart; the Hub serves the new files at once), `--reboot` (reboots the Hub instead of restarting the services), `--no-backup`, `--stage-remote-ota` (copies a local `remote_ui.ota.gz` to `/tmp/remote_ui.ota.gz` on the Hub, in RAM, as the image for a remote update) and `--dev-btstack` (from a git checkout only: installs `build/output/hub_btstack_dev`, the Bluetooth daemon built with the BTstack info logs; with `touch /data/harmony/bt_packet_dump.conf` and a restart it also logs the packets. A release build logs packets and errors only. A crash line of the dev build resolves with `build/output/hub_btstack_dev.debug`; a later deploy without the option puts the release build back. Each GitHub release also carries `hub_btstack_dev_v<version>.tar.gz` with the dev build and both `.debug` files of that release). From a git checkout the deploy builds the web UI itself, so `npm` must be installed; the packages are installed when missing.

**A second-hand Hub**: the first deployment brings the Logitech setup already on the Hub (its
devices and activities) into Harmony-NG, and names the activities it brings in. When they are
the previous owner's, deploy with `--start-fresh` (`install_hub.py --start-fresh` on a first install): the Hub starts with no devices and activities,
later deployments leave the old setup out too, and the stock files stay on the Hub (a restore to
stock uses them). To bring it in after all, deploy with `--import-stock-setup` while the Hub has
no devices or activities of its own yet. A Hub that already has a Harmony-NG setup keeps it either way.

**The stock setup after the switch to Linux 6.18**: the switch erases the stock files from the Hub, but its backup keeps the stock data partition (`backups/<hub>-<time>/data.bin`). `python tools/stock_config_import.py show <backup-dir>` lists the stock activities and devices in it. `python tools/stock_config_import.py apply <backup-dir> --hub <hub-ip>` migrates them as a deploy does and puts them on the Hub:
- It replaces the Hub's devices, activities and remote maps. It writes the maps the migration makes (it prints which map goes to which remote slot) and removes the Hub's other maps of slots 1 to 6, of the Elite and of the Bluetooth remote, which would name the old devices. The Hub's `settings.json` stays. The exported files hold no Wi-Fi passphrase: the stock setup has none.
- It saves the Hub's configuration to the backups folder first (`<hub>-config-before-stock-import-<time>.tar.gz`, readable only by you), and keeps the migration's list of left-out stock commands there too (`migration_report_<hub>_<time>/`), as a deploy does.
- It copies every file as `.new` first. Only when all copies arrived does it stop the Hub's services, move the files into place and start the services again, in one step: a copy that fails changes nothing. It prints the maps it removed, and the command that puts the saved configuration back (it stops the services, removes the files the import wrote, unpacks the saved copy and starts the services). After an import that stopped halfway, that command uses the copy saved before the first try.
- It refuses a Hub that has devices or activities of its own (also a file it cannot read) unless you add `--replace`, and a backup whose migration gives no devices. After an earlier, unfinished import (its mark is on the Hub), the activities on the Hub count as that import's own; devices on the Hub still need `--replace`. When the link to the Hub is lost while the files are moved into place, the tool says the result is unknown: run it again if the mark `/data/harmony/config/.stock_import_unfinished` is on the Hub (it is set before the first file is moved and names the saved copy to go back to). The command to undo the import that the tool prints is for a Linux or macOS terminal, on Windows for WSL (PowerShell has no `<`). `--dry-run` lists the files it would write and remove, and changes nothing.
- `export <backup-dir> --out <folder>` writes the migrated files to a folder instead.
- The stock Bluetooth pairings are a separate step: `tools/stock_bt_import.py` (see "Bluetooth pairings of the stock Hub").

The installer automatically:
1. Validates available flash memory before writing.
2. Installs `hub_daemon` (Hub micro-daemon) to `/data/harmony/bin/`.
3. Deploys the startup scripts, and the rescue BusyBox of the fallback boot to `/cache/kernel6` (`bin/busybox` of a git checkout, the `LINK=static` build; `tools/bin/busybox` of the release bundle).
4. Deploys the legacy web UI to `/cache/www/` and the web app to `/cache/www/app/`.
5. **Device and activity icons**: when the icon archive is not built yet (`icons.tar.gz` in the folder of the release bundle, `build/icons.tar.gz` in a git checkout), the script offers to build it (with no input to read, as in a script, it goes ahead; `--no-icons` skips the question). It takes the 1,350 stock icons from a rooted Harmony remote's backup on this computer when there is one (`backups/remote/*.tar`, written by `setup_remote.py`: `remote/setup_remote.py` in a git checkout, `tools/setup_remote.py` in the release bundle; here or in a `harmony-remote-*` folder next to this one), else it downloads the Elite remote firmware (`remote_111_4.15.330.hfw2`) from Logitech and extracts them (7-Zip must be installed), and stages the archive to `/cache/icons.tar.gz` on the Hub. This happens once, only when the Hub needs it: about a minute after it starts, the Hub copies the stock icons its configuration uses to `/data/harmony/stock_icons` and removes the archive, unless it was deployed with `--icon-archive`. A Hub that already kept its icons gets no archive. When Logitech's update service does not answer it gives up after one 5 s check. Without icons Harmony-NG works as before, with plain icons; put a `.hfw2` in `firmware/` or a remote backup in `backups/remote/` and deploy again to add them.
6. Restarts the services (`init.sh restart`) and checks with `pidof`, for up to 60 s, that a new `hub_daemon` runs (one that was not running before the restart). When the Hub stops answering over SSH during that wait, it says so. With `--reboot` it reboots the Hub and checks nothing; with `--webui-only` it restarts nothing (only flushes the flash). It requests no API: open `http://<YOUR_HUB_IP>:8089` to check the Hub answers.

The installer also changes the Hub outside `/data/harmony` and removes old files, on every run:
- links every BusyBox applet into `/cache/bin` and removes the links to it that older versions made in `/usr/bin` (a login shell has `/cache/bin` on its PATH; a command sent over ssh without one has only the stock applets, so call `/cache/bin/busybox <applet>` there), writes `/etc/profile.d/00-harmony.sh` (PATH) and rewrites `/root/.profile` and `/home/root/.profile`;
- renames `/data/harmony/mqtt_config.json`, `elite_remote_map.json` and `bt_devices.json` to their current names (`mqtt.json`, `remote_slot1_map.json`, `bt-devices.json`) when no file of the new name exists, and deletes them otherwise; deletes other files of older layouts without converting them, among them `/data/harmony/devices.json`, `/data/devices.json` and `/data/activities.json`; the current configuration lives in `/data/harmony/config/`. `--dry-run` lists this step as one line.

### Stock configuration import

On the first deploy (no `/data/harmony/config/devices.json` on the Hub yet), the deploy script copies the stock Logitech files from `/data/resources` and converts them with `tools/migrate_hub_configs.py`:

| Stock | Harmony-NG |
| :--- | :--- |
| Devices and their commands (`DeviceList.json`) | `devices.json`, with short device ids (`1`, `2`, ...). IR commands get no `repeats` field: stock keeps the count of a press per device. That count, the device's `PressMinRepeats` in the Logitech account, becomes the device's `pressMinRepeats` (left out when the account has none: the Hub then uses 3, as stock does), so a press sends the same infrared frames as on the stock Hub (docs/API.md 5.1) |
| Devices with more than one transport (the device's `Transport` bitmask, e.g. 33 for a TV with IR and a Bluetooth keyboard, 65 for network and IR; each command has its own `TransportType`) | A `Combined` device (docs/API.md 3.10). Each command keeps its own transport: IR (1), Bluetooth (32, `HID:` codes) and the network (64) of a Roku, whose commands become commands of the `roku-ecp` plugin. `transports` lists IR first, so a step or key that names no transport stays on IR as before. A command name on two transports (65) is kept on both, and the steps and keys that name it get `"transport": "ir"`. A Roku with network commands only becomes a `roku-ecp` device. The stock config has no address for a network device: install the plugin and set the address in the device's plugin settings. Older firmware loads a `Combined` device as an IR device and drops its other transports at its next save. The deploy migrates the stock configuration with the tool of the release it installs, so this only matters when the output of a newer checkout's migration is copied by hand to a Hub that runs an older release |
| Inputs (`InputFeature.Inputs[]`) | Each device's `inputs` list (docs/API.md 3.2): every input named as in stock, with the command that selects it. An input whose earlier commands only close a menu (a Samsung TV's "TV" is Exit, Exit, InputTv) takes its last command, the one stock puts last to select the input; the Exit presses before it are not kept, and the migration warns for each such input. Any other input of several commands that is a fixed sequence (an Onkyo's "FM" is InputTuner, InputFM) becomes a new command of the device, a macro named `Input <input>` (`Input FM`) with the same commands and the waits stock had between them, and the input names it; the activities that select that input send the macro, which the Hub sends as its own steps before the next one (docs/API.md 4.3), and the migration warns for each such input. An input that walks through the device's source menu from where it opens (Source, DirectionDown, Select: a navigation key before any command that selects an input by itself), an input whose command is a navigation key, an input of more steps than a macro holds (32), and inputs with different names that end up with the same command or sequence (HDMI 1 = Source and HDMI 2 = Source, Source) are left out with a warning: the activities still send their steps |
| Power settings (`PowerFeature`): power-on delay, discrete on/off actions | Each device's `powerOnDelay`, `powerOnSequence` and `powerOffSequence`. Toggle-only devices keep empty sequences and use their `PowerToggle` command |
| Activities, their devices and the input each device is set to (`ActivityList.json` roles) | `activities.json`, with the input commands at the start of each activity's start sequence |
| Remote button maps (`MapList.json`) | One map per stock remote, told apart by the remote model at the start of each map's `ButtonMapIdentifier` (`16417` a touchscreen remote, `16422` a Companion, `16414` a Smart Control), since every remote of a Hub carries the same `RemoteId`. The remote with screen buttons goes to `remote_slot1_map.json`, the others to the slots after it (`remote_slot2_map.json` to `remote_slot6_map.json`): the keys of each activity, the keys of each device (device browser), each activity's screen buttons, its number pad (the stock screen buttons of `FunctionGroupType` 2 whose command is `0` to `9`, the dash `-`, `.`, `*` or `NumberPlus`, or Enter `Enter`, `NumberEnter`, `#` or `ENT`: the names the stock remote knows, in any case) as its keys `Number0` to `Number9`, `NumberPlus` and `NumberEnter` rather than as screen buttons (a hard key of the same name wins; of two pad buttons for one key the last wins, as on the stock pad; a pad button left without a key stays a screen button), the page it opens on (`startPage`: an activity whose stock `StartScreen` in `ActivityList.json` is `Favorites`, a Watch TV activity the stock remote opened on its favourite channels, which are its number pad when it has none, gets `"favorites"` when its map has favourites, else `"numpad"` when its digit keys came from its number pad buttons; the stock favourite channels are not imported, so such an activity opens on its pad here. An activity with `StartScreen` `Commands` opens on its commands as before), its home control keys (`HomeControl1` to `HomeControl4`, `HomeControlPlus` and `HomeControlMinus`) as `Ha1` to `Ha4`, `RockerUp` and `RockerDown`, its gesture pad (the `GestureRemoteButton` entries) as its keys `SwipeUp`, `SwipeDown`, `SwipeLeft`, `SwipeRight` and `Tap`, the keys of the touchscreen remote's gesture screen (each gesture's own action; a gesture cleared on the remote has none), and the activity keys of its `Root` map (a Companion's or Smart Control's) as the "no activity" entry (`-1`). The pad, the gesture screen and `startPage` need a remote updated to this release: until then the migrated digits are only in the Device Browser, and the gestures have no screen to come from. A stock map with nothing left to import, empty or with every button skipped, gets the default keys, as a missing one does |
| Time zone (`Context.json`, `Locale.UserTimeZone`, else `Locale.TimeZone`; stock writes it in lower case, `europe/rome`) | The `timezone` setting (docs/API.md), under the name the Hub knows (`Europe/Rome`; an older name such as `Asia/Calcutta` becomes `Asia/Kolkata`). A name the Hub does not know is left out with a warning, and the Hub stays on UTC until the time zone is set in the Hub settings. The deploy uploads `settings.json` only when the Hub has none yet, so a Hub whose settings were already saved keeps its own time zone |

Not imported; the migration prints a warning for each:
- Long presses and double presses, those of the gestures included: a gesture's hold (`SwipeUpHold`...) and the double tap (Harmony-NG has no equivalent yet). A gesture with only a hold gets no key.
- Gestures whose action is not a device command (the stock play/pause toggle, a sequence), gestures in a device's map, and the gesture keys the stock config copies to a Smart Control's maps (that remote has no gesture screen).
- Inputs that the stock config selects by stepping through a Source key (common on soundbars), as activity steps and as the device's input list. Add the steps to the activity by hand.
- Input list entries for an input without actions, one whose command was not migrated, one reached through a menu, and inputs that end up with the same command.
- Commands of a transport Harmony-NG has no equivalent for: classic Bluetooth (8, a PS3 or Wii), an RF dongle (2), and the network commands (64) of devices other than a Roku (Sonos, HEOS). They are listed with their stock code in `report/migration_dropped.json` of the destination folder, which is not uploaded to the Hub. The deploy shows the migration's warnings, keeps that folder in the backups folder on this computer, next to the stock backup (`migration_report_<hub>_<date>/`), and prints how many commands were left out and where the list is.
- Screen buttons beyond the config push limit of 240 per remote, which is shared out between the activities.
- Device command keys of a remote's `Root` map: the Hub uses the "no activity" entry for every key the running activity leaves unmapped, so they would be sent in every activity. Only the keys that start an activity are kept.
- The button maps of stock remotes beyond the 6 RF slots.
- Home automation bindings of the home control keys (light, plug and dimmer keys): a stock Hub mostly drove them through `AutomationConfig.json` (Hue lamps and plugs), not through the key maps. Only bindings in the key maps are migrated, and the migration gives no warning for this.

**Bluetooth devices** (e.g. an NVIDIA Shield) have to be paired again: Harmony-NG uses its own Bluetooth stack, so the deploy does not carry the stock pairings over. On a Linux 6.18 Hub, `tools/stock_bt_import.py` can add them from the switch's backup afterwards (see [Bluetooth pairings of the stock Hub](#bluetooth-pairings-of-the-stock-hub)). A host paired by mistake, or one you no longer use, can be removed with **Forget** in the Bluetooth host list of the web UI.

The deploy only imports when the Hub has no configuration yet. To run the import again, for example to read its warnings, on a machine with this repository:

```bash
mkdir -p stock
scp -O -r -i ~/.ssh/harmony_owner_ed25519 root@<YOUR_HUB_IP>:/data/resources stock/
python3 tools/migrate_hub_configs.py --src stock/resources --dest migrated
```

To use the result, back up `/data/harmony` on the Hub first, copy `migrated/config/*` to `/data/harmony/config/` and `migrated/*.json` to `/data/harmony/`, then reboot the Hub.

The tool also takes a Harmony-NG configuration folder or a backup bundle (`--src`). The RF protocol carries 4 bytes of a device id, so a device whose id is longer gets the lowest free number as its id (a number no device has and no activity or remote map refers to, so a reference left over from a deleted device never points at it); devices whose id fits keep it, and every reference follows (activities, power sequences, the Bluetooth trigger, the remote maps and the hosts of an old `bt-devices.json`). The migration lists each renumbered id in its warnings.

### SSH host keys

The host tools (`deploy_hub.py`, `backup_hub.py`, `root_hub_usb.py`, `restore_stock.py`, `factory_reset.py`, `deploy_remote.py`, `setup_remote.py`) record a device's SSH host key the first time they connect, in `~/.ssh/harmony_ng_known_hosts` (`$HARMONY_KNOWN_HOSTS` names another file), and refuse to connect when the device later shows a different key. A device that was rooted again, factory reset or replaced has a new key: the tool then stops and names `--reset-host-key`, which forgets the recorded key of that address, so the next connection records the new one. Check that the device at that address is yours before you reset its key.

- The key is recorded under the address or name you give the tool, in lower case (`HostKeyAlias`), so `--reset-host-key` with the same address finds it. A Hub used by name and by address has one entry for each: after its key changed, reset it under each spelling you use.
- The file belongs to the account that runs the tool: Windows and WSL, or a run with `sudo` and one without, each have their own. A key forgotten in one is still recorded in the other, and the tools run from there stop and name `--reset-host-key`.
- If the file cannot be written (for example a `~/.ssh` owned by root after a run with `sudo`), the tools stop at their start, before any USB or device work, and name the file; fix its owner or set `$HARMONY_KNOWN_HOSTS`.
- `accept-new` needs OpenSSH 7.6 or newer (Windows 10 and 11 ship a newer one). An older client refuses the option, and the tools report that they cannot reach the device.
- An entry for the remote that an older `setup_remote.py` wrote to `~/.ssh/config` is not changed; only `ssh` by hand uses it.
- The remotes' USB address, `192.168.2.1`, is the exception: its keys are kept in `<file>_remotes` next to the file above (`~/.ssh/harmony_ng_known_hosts_remotes`), and a changed key there is replaced with a log line instead of stopping the tool (every remote answers there over its own cable; see the remote guide). The rule follows the address, not the tool, so a Hub at any address keeps the strict check. Keys of `192.168.2.1` recorded in the main file by an older release are no longer used.
- The Hub's SSH server loads only an Ed25519 host key. A Hub that had only the stock RSA key gets an Ed25519 one when the server is installed; `deploy_hub.py` reads it over the connection it just checked and records it next to the RSA one. A Hub updated by OTA from v2.5.3 or older gets the key without that step: a client that recorded only its RSA key then reports a changed key, and `--reset-host-key` records the new one.
- If `root_hub_usb.py` meets a changed key after rooting, the Hub is rooted and only the stock backup is missing: `python tools/backup_hub.py <YOUR_HUB_IP> --reset-host-key` records the new key.

### Root's Ed25519 key

The Hub's SSH server takes Ed25519 user keys only. `deploy_hub.py` and an OTA update install it only when root's `/home/root/.ssh/authorized_keys` on the Hub holds an Ed25519 key line the server accepts, and `deploy_hub.py` only when this PC also logs in with that key. Otherwise they keep the current server and install the rest: `deploy_hub.py` prints `[!] dropbearmulti NOT updated` and ends with exit code 1, and the update log shows `[!] dropbearmulti not updated`. A Hub rooted with an RSA key gets this until an Ed25519 key is added:

```bash
# On this PC (skip if ~/.ssh/harmony_owner_ed25519 exists)
ssh-keygen -t ed25519 -f ~/.ssh/harmony_owner_ed25519
# Append it, logging in with the key that works today (the echo ends a last line that has no newline)
ssh -i <YOUR_CURRENT_KEY> root@<YOUR_HUB_IP> 'echo >> /home/root/.ssh/authorized_keys; cat >> /home/root/.ssh/authorized_keys' < ~/.ssh/harmony_owner_ed25519.pub
# Check the new key alone, then deploy with it
# (a new connection: with ControlMaster in ~/.ssh/config it would else reuse the login above)
ssh -i ~/.ssh/harmony_owner_ed25519 -o IdentitiesOnly=yes -o PubkeyAcceptedKeyTypes=ssh-ed25519 \
    -o ControlMaster=no -o ControlPath=none root@<YOUR_HUB_IP> true
python build/deploy_hub.py <YOUR_HUB_IP> --key ~/.ssh/harmony_owner_ed25519   # release bundle: python deploy_hub.py ...
```

In Windows PowerShell, which has no `<`, the append is `Get-Content $env:USERPROFILE\.ssh\harmony_owner_ed25519.pub | ssh -i <YOUR_CURRENT_KEY> root@<YOUR_HUB_IP> "echo >> /home/root/.ssh/authorized_keys; cat >> /home/root/.ssh/authorized_keys"`.

The line must start with `ssh-ed25519 ` and the whole key, or with one options field the server knows (for example `no-pty`; it refuses a line with an option it does not know, such as OpenSSH's `from=`), one blank and then the key. The checks answer no for a key with blanks in front but no options, a cut key, an Ed25519 key written as the comment of an RSA key, and two keys joined on one line: the server would not let that key in either.

### The Linux 6.18 Hub system

> [!CAUTION]
> **Power Safety**: You are strongly advised to **only** install or update the Linux 6.18 kernel when the Hub is powered from a **battery-backed device** (e.g., a power bank or a laptop). Cutting or losing power during the flash write or first reboot risks **soft-bricking** the Hub, which cannot be fixed by a hardware factory reset and requires **serial UART recovery** ([OFFLINE_UNBRICK_AND_ROOT_GUIDE.md](OFFLINE_UNBRICK_AND_ROOT_GUIDE.md#6-recover-a-hub-whose-kernel-does-not-start)). The `install_kernel6.py` script will ask you to confirm this before proceeding.

Harmony-NG 4 runs on its own Linux 6.18 system (kernel, root file system, one data partition) instead of the stock 2.6.31 firmware. Only the install tool switches a Hub to it; an online update never does (it only updates a Hub that already runs it).

```bash
# Cross-platform (Windows, Linux, macOS), from the repository root or the release bundle:
python tools/install_kernel6.py <YOUR_HUB_IP>
```

If a kernel installation or update was interrupted by a power cut and the Hub no longer boots, see [Recover a Hub whose kernel does not start](OFFLINE_UNBRICK_AND_ROOT_GUIDE.md#6-recover-a-hub-whose-kernel-does-not-start) (`tools/uboot_mm_load.py` with `kernel6/harmony-hub-recovery.uImage`).

On a stock Hub the tool first backs up the kernel, root, data, cache and mfg partitions to `backups/<hub>-<date>/`, removes the stock-era Harmony-NG binaries (and, if the data partition is still short of room, the web UI and icons), stages the new system, writes the kernel and restarts. On a Hub with an older 6.18 install it merges the data and cache partitions into one (everything in `/cache` except the boot flags goes). On a Hub that already has one data partition it updates the kernel and root file system. In every case the Hub writes its root file system at the first boot (a few minutes, **do not cut the power**). The tool then waits for it and runs `deploy_hub.py`.

On a stock Hub the tool counts the room before it stops or backs up anything: the free space of the data partition plus about half of the files it may remove (the flash stores them compressed) must hold the root file system image; when they do not, it says how much is missing and names the largest other files in `/data`. That half is an estimate: when the files freed less, the tool stops after removing them and says so (free room over SSH, then run it again). On a 6.18 Hub it measures before stopping Harmony-NG, and on the old layout starts it again when the room is still short. The rescue BusyBox (the static shell of the fallback boot, about 1.3 MB) goes next to the image when there is room left, else into `/cache/kernel6` after the first boot. A factory reset of a 6.18 Hub removes it; the next `deploy_hub.py` puts it back. When the kernel write fails, the tool says whether anything was written: "wrote nothing" leaves the old kernel whole; otherwise do not restart the Hub and run the tool again at once. A second run keeps the image the first one staged and needs no room for it (an update that wrote nothing removes its staged image again, so it is copied anew). On a stock Hub a second run in the same boot takes no second backup when the first one is complete on this PC and Harmony-NG was not deployed again since: that one is for the rollback. After a restart a second run backs up the Hub as it is then (without Harmony-NG); it says so and names the older complete backups. Keep the first run's backup for the rollback (the tool names it when the kernel write fails).

Hubs with 32 MB of RAM (the older ones; about 30 MB usable): whether the 6.18 system with Harmony-NG, and an online update (package, unpacked package and kernel image in RAM at once), fit in that memory has not been measured yet. The tools do not refuse such a Hub.

Back to the stock firmware, as it was at the switch:

```bash
python tools/rollback_kernel6.py <YOUR_HUB_IP> backups/<hub>-<date>
```

A Hub with U-Boot-NG (USB recovery, `--uboot-ng`) keeps it on the stock firmware too. The stock kernel goes behind U-Boot-NG (0x70000) and U-Boot-NG starts it with the stock U-Boot's boot arguments. The stock root goes back to 0x1f0000, where the stock kernel looks for it. U-Boot-NG counts the stock kernel's boots but never starts fastboot for them: only **Pair held at power on** starts fastboot (amber), and this replaces the stock factory reset on that button. Its count stays at 2 there, so the first 6.18 kernel written after the stock system gets five starts, not seven: its sixth start is fastboot, where the emergency mode would otherwise come. A rollback that is cut, or a stock system that no longer starts, is repaired over USB with the installer app; no serial console is needed. The installer app's repair writes the Linux 6.18 system of its release, not the stock firmware: the Hub then starts as a 6.18 Hub without Harmony-NG's programs. Run the rollback (or the install) again from there. `install_kernel6.py` later writes the 6.18 kernel behind U-Boot-NG again and leaves U-Boot-NG in place. A Logitech firmware update on the stock system would write its kernels over U-Boot-NG: the Hub then runs the plain stock firmware without USB recovery (`--uboot-ng` installs it again after the next switch).

---

## 5. Accessing the Web App & Android App

1. In your browser, navigate to:
   ```text
   http://<YOUR_HUB_IP>:8089
   ```
   This opens the Hub's web app (`/app/`). The legacy web UI is still at
   `http://<YOUR_HUB_IP>:8089/index.html`; each one links to the other (in the app: **Settings**,
   **App**, **About**; in the legacy web UI: **New app** in the header).
2. Choose the language in **Settings**, **App**, **Language** (the legacy web UI has a language
   selector in its header).
3. Download the Android companion app (`harmony-hub-release.apk`) from the [**Releases Page**](https://github.com/Harmony-NG/harmony-ng/releases) to control devices and activities directly from your phone. It still has the legacy interface; the web app also works in the phone's browser.
4. If authentication is on, log in once in the app. The app does not save your password: it creates a
   personal access token named "Android app (<phone model>, <date>)" for your account and keeps only
   that token. Log out in the app deletes the token on the Hub; an admin can also delete it in the
   token list (**Settings**, **Users and access**, **Access tokens**), where each token shows its owner. A new password
   does not log the app out: to lock out a lost phone, delete its token there. An operator account
   can hold 10 tokens; logging in again replaces the app's own token. If the app reports that
   `config/tokens.json` cannot be read, an admin moves it aside with `POST /api/auth/tokens-reset`
   (`{"confirm": true}`, see API.md 11.1); every token then has to be created again. The old file
   stays as `config/tokens.json.bad` until the next reset; delete it over SSH once looked at.

> [!IMPORTANT]
> **Authentication is off after install.** Until you turn it on, every device on your network is admin on the Hub's API and web UI (port 8089): it can change the configuration, install updates and send any command. Turn it on in the web app: **Settings**, **Users and access**, set up the **Administrator account** (name and password), then switch on **Require sign-in** and confirm with **Turn on**. In the legacy web UI (`/index.html`) it is on the **System** page, **User Accounts & Access Control**. Then use a personal access token for Home Assistant and scripts (`docs/API.md`, section 11). Commands sent over MQTT always run as admin, so the MQTT broker must be protected too (`docs/API.md`, section 8.1), and the Logitech protocol port 8088 (off by default) has no authentication at all.

### Hub on no network
When the Hub cannot join its Wi-Fi any more (a new router, a changed password) and the web UI is out
of reach, connect it to a computer over USB and set the network with
`python tools/set_wifi_usb.py --ssid "YourNetworkName"`: see
[ETHERNET_AND_NETWORK_SETUP.md](ETHERNET_AND_NETWORK_SETUP.md), section 5.

---

## 6. Factory Reset & Returning to Stock

To revert changes, test official firmware, or recover from an unexpected state. When the Hub is out of reach or does not start, begin with the [Offline Recovery and Unbrick Guide](OFFLINE_UNBRICK_AND_ROOT_GUIDE.md):

### Software Factory Reset (Web UI or SSH)
On stock-kernel Hubs, the web UI's "Revert to Stock Firmware" and `python tools/factory_reset.py --target hub --hub-ip <YOUR_HUB_IP>` both run the Hub's one reset script, `factory_reset.sh`. It puts back the stock boot files (`/etc/init.d/rcS.local`, `/etc/network/interfaces`) and deletes what harmony-ng keeps on the Hub: devices, activities and button maps, web UI accounts and tokens, the MQTT settings with their password, the Bluetooth keys, the Wi-Fi configuration (back to the stock firmware's copy, so the Hub needs Wi-Fi setup again) and SSH access. Save a backup first (`python tools/backup_hub.py`) to keep any of it. On Linux 6.18 Hubs, `factory_reset.sh` and the web UI reset are blocked because they cannot restore the stock kernel and root filesystem; use `python tools/rollback_kernel6.py <hub-ip> <backup-dir>` over SSH instead.

`tools/factory_reset.py` asks for the typed word `FACTORY-RESET` (`--force` skips the question) and saves a Hub backup before the reset unless `--no-backup` is given. `--target all` resets the Hub and then the remote (`--remote-ip`, default 192.168.2.1), `--key <file>` picks the SSH key. `--restore-backup [file]` resets nothing: it runs `tools/restore_stock.py` with that backup (without a file, the latest).

It removes harmony-ng's data only. The stock firmware's own data stays (`/data/resources` with the devices and activities of the Logitech era, unless it was emptied as described under the stock import, the account ids in `/data/luaworks`), and so do a few harmony-ng leftovers without secrets (`/cache/bin`, `/cache/modules`, `/etc/TZ`, `/etc/ntp.conf`). Use the hardware reset below to wipe everything, for example before the Hub changes hands.

### Hardware Factory Reset (Zero-Disassembly Method)
1. **Unplug the micro-USB cable** from the back of the Hub.
2. **Press and hold the Pair/Reset button** on the rear of the Hub.
3. While holding the button, **plug the micro-USB cable into your PC**.
4. Keep holding until the front LED flashes red rapidly (15–20 s on the stock kernel, about 20 to 30 s on Linux 6.18; go by the light), then release.
5. On a stock-kernel Hub, the Hub formats the writable overlay (`/data` and `/cache`) and reboots to pristine stock SquashFS firmware (~30–45s); the front LED pulses red slowly.
6. On a Linux 6.18 Hub, the Hub erases the whole `data` partition (`/data` and `/cache`, including Harmony-NG, icons, plugins, rescue BusyBox, Wi-Fi config, and SSH keys; only the Bluetooth chip's stock files are kept, see below) and boots into the Linux 6.18 base system with USB Ethernet (`192.168.7.1`) and USB setup (`046D:C129`) active. To get back in over SSH:
   - Install your SSH public key (and optionally Wi-Fi) over USB: `python tools/set_wifi_usb.py --ssh-key ~/.ssh/harmony_owner_ed25519.pub`
   - Connect via `ssh root@192.168.7.1` to re-deploy Harmony-NG (`python build/deploy_hub.py 192.168.7.1`, from the release bundle `python deploy_hub.py 192.168.7.1`) or revert to stock (`python tools/rollback_kernel6.py 192.168.7.1 <backup-dir>`).

#### Bluetooth after a factory reset (Linux 6.18)
The Bluetooth chip needs three files of the stock firmware (`csr8811-a06.psr`, `csr8811-a08.psr`, `csr8811-a08-pb1.psr`). No Harmony-NG download holds them: the switch to Linux 6.18 copies them from the stock system to `/kernel6/firmware` on the Hub. A hardware factory reset now keeps them, but a Hub with the kernel of v4.0.0 erased them. With v4.0.0 Bluetooth then stays off: the Bluetooth page says `BTstack daemon stopped`, and the system log repeats `Bluetooth radio did not attach`. Later versions start the chip with its basic settings about a minute after the boot; the system log then says that the file is missing. Bluetooth works that way, but without the chip maker's fixes, so putting the files back is better.

To check, run `ls /lib/firmware/` on the Hub over SSH. When the three files are missing, put them back in one of these ways:

- **From another Hub**: copy `/lib/firmware/csr8811-*.psr` of a stock Hub, or of a Linux 6.18 Hub whose Bluetooth works, to `/kernel6/firmware/` on this one (`mkdir -p /kernel6/firmware` first), then restart it. The files hold no address or other data of a Hub: the Bluetooth address is added at each boot.
- **From an extracted stock root file system**, or any folder that has the files in `lib/firmware/`: `python tools/install_kernel6.py <hub-ip> --stock-root <folder> --no-deploy` adds the missing ones (it also updates the kernel and system when the Hub's differ from the ones beside the tool), then restart the Hub.
- **From the backup of the switch, read on the PC**: `python tools/stock_bt_import.py apply <backup-dir> --hub <hub-ip>` reads the files from the stock root file system in the backup (`root.bin`; no other program needed) and copies the missing ones, and any that differ from the backup's, to `/kernel6/firmware` (each as a `.new` file first, checked, then moved). It also adds the stock Bluetooth pairings (below). Restart the Hub afterwards (the tool says so). `python tools/stock_bt_import.py export <backup-dir> --out <folder>` writes the files to a folder instead.
- **From the backup of the switch, by going back**: this puts the Hub back as it was on the day of the switch, so everything changed since is lost. Keep it first:
  1. In the web app, download the full backup bundle with its passwords and keys (**Settings**, **Backup**, turn on **Include passwords and keys**, then **Full backup**; the legacy web UI downloads it without them). Keep the file private. It holds the devices, activities, button maps, settings and Bluetooth pairings, not the plugins.
  2. Go back to stock: `python tools/rollback_kernel6.py <hub-ip> <backup-dir>`.
  3. Switch again: `python tools/install_kernel6.py <hub-ip>`. It copies the files from the stock system and deploys Harmony-NG.
  4. Restore the bundle in the web app (**Settings**, **Backup**, **Restore**) and install your plugins again.

#### Bluetooth pairings of the stock Hub
The stock Hub kept a link key for each Bluetooth host it was paired with (a Fire TV, a computer; a PS3 keeps none, as it registers the Hub without one). The switch to Linux 6.18 keeps the stock data partition in its backup (`backups/<hub>-<time>/data.bin`), and `tools/stock_bt_import.py` reads the keys from it:

- `python tools/stock_bt_import.py show <backup-dir>` lists the paired hosts and the chip's files in the backup.
- `python tools/stock_bt_import.py apply <backup-dir> --hub <hub-ip>` adds the keys to the Hub's Bluetooth key store (`/data/harmony/btstack_keys.tlv`), and a keyboard line for each added host to `/data/harmony/bt_host_profiles`. Hosts paired with Harmony-NG since keep their own key. The Bluetooth service stops for a few seconds while the file changes; a host paired in that moment is kept (the tool reads the store again). `--dry-run` shows what would change and changes nothing.
- What an imported host gets: the link key lets it open the link to the Hub without a new pairing, and its keyboard keys work. Media keys do not, until it pairs again: the stock Hub described them under another report than Harmony-NG, and a host keeps the description it read when it paired. The Hub sends them to such a host as keyboard keys where there is one of the same meaning, or not at all. The Hub connects to a host by itself only when the host's address is set on its device. Not yet tried with a real stock pairing.
- The keys work only on the Hub that made them: `apply` reads the address of the Hub's own chip (the adapter `hciconfig` lists on `Bus: UART`; a USB adapter may be `hci0`), takes only the keys of that adapter from the backup, and refuses a backup that has none of it. When the address cannot be read it leaves the keys out, still checks the patch files, and ends with exit code 1; `--force` adds the keys anyway (`--adapter <address>` picks one when the backup has several).
- The Hub keeps 16 hosts. A host with no room left is named, and has to be paired again after another one is forgotten. The imported hosts count as the oldest: when the store is full, a new pairing replaces a stock host before a host paired with Harmony-NG.
- Damaged nodes in `data.bin` are left out, as the kernel leaves them out; `show`, `apply` and `export` say how many, since a key may then be missing or older.
- The key store holds secrets: keep exported files private.

### Restore Stock with Full Configuration
On a **stock-kernel** Hub, to restore all your original Wi-Fi settings, devices, and activities from your automatic backup, run `restore_stock.py` after a factory reset: the hardware reset above, or the software reset `python tools/factory_reset.py --target hub --hub-ip <YOUR_HUB_IP>` (it asks you to type `FACTORY-RESET`, `--force` skips the question; it saves a `backup_hub.py` backup first, `--no-backup` skips that; then it deletes `/data/harmony` and puts the stock boot script back). On a Hub that still runs Harmony-NG, `restore_stock.py` does not bring the stock system back by itself: it only replaces the contents of `/cache` and `/data`, so the Harmony-NG boot script (`/etc/init.d/rcS.local`) and `/data/harmony` stay. On a **Linux 6.18** Hub, `restore_stock.py` is not used—use `python tools/rollback_kernel6.py <hub-ip> <backup-dir>` instead.

```bash
# All-in-one restoration:
python tools/restore_stock.py

# Or specify a custom backup file:
python tools/restore_stock.py --backup backups/stock_hub_backup_latest.tar

# Or restore pure stock with SSH removed:
python tools/restore_stock.py --pure-stock
```

`restore_stock.py` looks for the Hub on USB only as `046D:C129` (standard Hub). On a **Harmony Pro 2400** (no USB data port), with SSH still working, run it with `--skip-usb-root --hub-ip <YOUR_HUB_IP>`. After a factory reset, root the Pro 2400 again over LAN first with `python tools/root_hub_lan.py <YOUR_HUB_IP> --no-backup` (without `--no-backup` that run replaces `stock_hub_backup_latest.tar` with a backup of the reset Hub), then run `restore_stock.py` with `--skip-usb-root --hub-ip <YOUR_HUB_IP>`.

This automated tool gains root over USB HID, terminates background processes, extracts your backed-up `/cache` and `/data` partitions (plain uncompressed tar stream, no gzip on Hub), flushes SPI flash, and cleanly reboots back into your configured stock Logitech system.

What to expect when you run it:
- It asks you to type `RESTORE` before it changes anything (`--force` skips the question).
- Without `--backup` it takes `backups/stock_hub_backup_latest.tar`, else the newest `stock_hub_backup_*` file.
- After a factory reset the Hub has no BusyBox with `tar`, so the tool copies one from the PC: `tools/bin/busybox` of the release bundle. In a git checkout build it first with `TOOLCHAIN_VER=2017.05 LINK=static ./build/build_busybox.sh mips` (`payload/bin/busybox_stock`); without it the restore stops.
- The PC must reach the Hub's Wi-Fi address (port 8088 or 22), so both must be on the same network. `--wifi-ssid`, `--wifi-pass` and `--wifi-enc` work as in the root tool.
- When SSH on the Hub already works, `--skip-usb-root --hub-ip <YOUR_HUB_IP>` leaves out the USB step.

`--pure-stock` removes SSH access again (the Dropbear files and the boot trigger `/etc/tdeenable`) and the watchdog switch `/etc/nowatchdog`. It does not set the root password the root step emptied, so the Hub is close to, not identical with, a factory one.

---
