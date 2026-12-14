# Harmony-NG for Linux

This download includes **Setup** and **Companion**. Setup installs the bundled avias8 Harmony-NG 4.0.2 release, upgrades compatible v4 installations and manages backups. Companion controls an existing Harmony-NG Hub over your local network.

**Hardware testing preview.** Linux USB detection has been exercised with virtual devices. First installs, upgrades, migration and recovery still need physical testing. Start with a spare Hub or remote, keep a private backup and leave equipment you rely on unchanged. Converting stock firmware can leave a device unable to start. A successful USB check only confirms communication.

## Choose a download

Use a graphical Linux desktop with X11 or Wayland, glibc 2.39 or later and a working Vulkan driver. The build target is Ubuntu 24.04. Run `uname -m` to identify the CPU. Each download includes both apps.

| CPU | Ubuntu or Debian package | Portable archive |
| --- | --- | --- |
| x86_64 (Intel or AMD) | `harmony-ng-desktop-amd64.deb` | `Harmony-NG-Linux-x86_64.tar.gz` |
| aarch64 (64-bit Arm) | `harmony-ng-desktop-arm64.deb` | `Harmony-NG-Linux-aarch64.tar.gz` |

Download your file and `SHA256SUMS.txt` from the [same GitHub release](https://github.com/avias8/harmony-ng/releases/tag/linux-preview-1). From that folder run `sha256sum --ignore-missing -c SHA256SUMS.txt` and check that your file shows **OK**. These preview packages are unsigned.

### Install the desktop launchers

On Ubuntu 24.04 or a compatible system, run **one** matching command in your download folder.

```sh
sudo apt install ./harmony-ng-desktop-amd64.deb
```

```sh
sudo apt install ./harmony-ng-desktop-arm64.deb
```

Open **Harmony-NG Setup** or **Harmony-NG Companion** in your application menu. The package includes the USB access rule. Reconnect the USB cable after installation. If necessary, reload the rules as described below. Run both applications as your regular desktop user.

### Use the portable archive

Extract the complete archive and open the `Harmony-NG` directory in a terminal. Keep both applications, `hng-remote` and `Hub files` together. Use `./harmony-ng-setup` and `./harmony-ng-companion`. Prefix the commands below with `./` when running from this folder.

The archive needs Fontconfig, FreeType, XCB, xkbcommon and its X11 library, Wayland client libraries, a Vulkan loader and a Vulkan driver. Mesa's software driver also works. Include OpenSSH client tools and iproute2 for touchscreen installs. NetworkManager is optional for listing Wi-Fi networks. No system Python or Rust installation is needed to run the apps.

For USB access on a desktop with systemd-logind, install the included rule once. Skip this for Companion alone. The rule grants the active local user access to the listed Logitech USB devices. It does not grant world write access.

```sh
sudo install -m 0644 70-harmony-ng.rules /etc/udev/rules.d/70-harmony-ng.rules
sudo udevadm control --reload-rules
```

Unplug and reconnect the data cable. A remote shell may lack the active desktop session's USB permissions. Never launch either app with sudo.

## Try without hardware

```sh
harmony-ng-setup --preview
harmony-ng-companion --preview
```

These previews use simulated Hubs and remotes. In normal Companion, **Try demo** also opens a local simulation. Changes made there disappear when you leave it.

## Check USB without installing anything

1. Close other Harmony programs. Use a known micro-USB **data** cable directly to the computer, with one device at a time. Wake a touchscreen, or allow the Hub to finish starting.
2. In Setup, open **Check USB connection**, select **Hub** or **Touchscreen**, then choose **Check USB**. A touchscreen already in USB Ethernet mode needs the separate **Install on a remote** readiness check.
3. To share a result, choose **Copy report** and then **Open GitHub Issues**. Paste the report into the [Linux USB test form](https://github.com/avias8/harmony-ng/issues/new?template=linux-usb.yml). Include the device model, Linux distribution, kernel version, CPU type and package choice. Successful results help too.
4. Review your report before submitting. **Issues are public.** Leave out serial numbers, Wi-Fi credentials, addresses, access tokens, owner keys and backup files. Setup sends nothing automatically.

The same read-only tests are available in a terminal. Run `harmony-ng-setup --check-usb` for a Hub or `harmony-ng-setup --check-remote-usb` for a stock touchscreen.

Exit codes are 0 for a successful read, 6 when no matching device is found, 7 for an access issue, 8 for a touchscreen in USB network mode, 2 in simulation and 1 for another problem. A Hub result of `StockUnverified` means USB answered but the hardware or factory ID could not be confirmed for installation.

## Install on a stock Hub

- The guided first install is for the **standard Harmony Hub O-R0004** (USB `046d:c129`, skins 97 and 106). The **Pro 2400 Hub** has a power-only port. Its Ethernet first install is outside this wizard. The Pro 2400 **touchscreen** is a separate device.
- Review the remote section first. A stock Logitech touchscreen cannot control a converted Hub. Companion and Smart Control handsets pair directly without a firmware install.
- Select **Install on a Hub**. Connect the standard Hub with USB. Check the detected hardware and join a reachable 2.4 GHz network. The computer needs to reach the Hub on the same LAN. Use manual network entry if Wi-Fi scanning is unavailable. Sending Wi-Fi settings changes the Hub.
- Choose whether to import the Logitech setup or start fresh. Review the selection and the touchscreen warning. The installer checks the factory identity, sets up owner access, verifies a stock backup, switches the Hub system and deploys and checks the bundled software. USB permission alone never starts an installation.
- Keep USB, power and Wi-Fi connected. Disable computer sleep and leave Setup open. If interrupted, keep the device powered and follow the error shown. Avoid repeated resets. Check imported activities and devices before using them.

For an existing compatible Harmony-NG v4 Hub, use **Upgrade a Hub** on the same network with the original owner key. Use **Manage a Hub** for configuration, pairing and recovery from matching backups. Setup cannot verify a backup made for another unit.

## Install on a touchscreen remote

Setup recognizes Touch, Ultimate, Ultimate One, Ultimate Home, Elite, 950 and Pro 2400 touchscreen models when the factory information is readable. These are candidate models for testing. Physical compatibility is unverified.

1. Fully charge one spare remote and connect it directly by data cable. Leave the charging cradle and other touchscreen remotes disconnected. Have at least 512 MB of free space for the backup.
2. Select **Install on a remote**, then **Check remote**. Confirm the model and firmware. Stop if anything looks wrong. Setup does not upgrade old Logitech firmware first.
3. On a stock remote, **Convert and continue** changes the remote to owner-authorized USB networking and restarts it. **This first change happens before a backup can be made.** Cancel to leave it untouched.
4. Wait for the USB Ethernet interface. If it needs manual configuration, use the desktop network settings for that USB interface only. Use IPv4 address `192.168.2.2/24` with no gateway or DNS. Keep it off the default route. Resolve any conflict with an existing `192.168.2.0/24` network before continuing. Setup checks that traffic to the remote takes its direct USB route.
5. After verifying the same remote, Setup separately offers **Back up and install**. This saves and verifies the backup before replacing the interface. A remote already in owner-authorized USB mode starts at the applicable install or update review. Always use the same owner key. Leave the cable attached until verification finishes.
6. Use **Remotes** in Setup to pair if needed and check that physical buttons reach the Hub. A **Companion** or **Smart Control** handset skips the USB installer and pairs directly.

## Use Companion

Select a nearby Hub or enter its address. Plain HTTP defaults to port 8089. Use it only on a trusted local network. HTTPS needs a valid certificate and defaults to port 443. Sign in with the Hub account if requested. **Sign in once** keeps access in memory. For a local Hub with a verified identity and support for revocable tokens, **Sign in and remember** stores only the Companion grant and its account metadata. Passwords are never saved. Custom addresses with a different port or HTTPS use one-time sign-in.

Native Companion uses the unlocked default Secret Service collection. Flatpak uses the Secret portal for its encrypted keyring. If storage is unavailable, unlock your keyring and reconnect or sign in once. An automatic return requires a single saved account and a matching Hub identity and address. **Saved accounts → Forget this Hub** removes local access only. **Sign out** requests revocation on the connected Hub. If the Hub was offline, check its token list.

Linux debug builds display the checked-in handset photos. Release builds use drawings unless the builder explicitly stages approved images with HNG_REMOTE_PHOTOS.

- Browse an activity to review its devices and start and stop sequences. **Start** operates equipment. **All off** ends the current activity.
- Select a device for direct commands. Click a command to send it immediately. Unavailable buttons are dimmed. The pad respects the preferred paired touchscreen's map when available and uses device command matching for missing keys.
- Hover over a pad key to see which device and command it controls. Click a pad key for keyboard control. Use arrows, Enter, Backspace, Space, H, P, M, minus and equals for navigation, selection, back, play, home, pause, mute and volume. The **Remotes** view shows live key feedback when the event connection is available.
- Administrators can create and edit activities and adjust device settings. Save re-reads the Hub and checks for conflicting edits. Someone can still edit between that read and the write. If a save cannot be confirmed, close the draft and check the refreshed list before trying again. Configuration changes do not update remote firmware.

## Keep your recovery files

Backups are under `$XDG_STATE_HOME/harmony-ng/backups`, normally `~/.local/state/harmony-ng/backups`. Touchscreen archives are in `remotes` inside that directory. Use a private location accessible only to your account. Setup also uses the Harmony owner key in `~/.ssh` and a separate Harmony known-hosts file. Keep encrypted copies of backups and keys. Never share them in support requests.

Removing the package with `sudo apt remove harmony-ng-desktop` or deleting the portable folder leaves this private state intact. If you installed the portable rule manually, remove only that copy from `/etc/udev/rules.d` when it is no longer needed.
