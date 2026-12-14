# Harmony-NG Companion for Linux

[Download Companion](https://www.avivarma.ca/harmony-ng/companion/) · [Report an issue](https://github.com/avias8/harmony-ng/issues)

Use a computer as a remote for an existing Harmony-NG Hub on your home network. You can try the demo without a Hub. Companion runs on X11 and Wayland and needs a working Vulkan driver. Mesa's software rendering also works.

**Already installed Linux Setup and Companion together?** You have Companion. Open **Harmony-NG Companion** from the applications menu. These separate downloads are for people who only want the controller. The standalone launcher is called **Harmony-NG Companion Preview**.

## Choose one installer

Use the Intel or AMD build for most PCs. Choose Arm for a 64-bit ARM computer such as a Raspberry Pi running a 64-bit desktop. If unsure, run `uname -m`. The answer is usually `x86_64` or `aarch64`.

| Linux desktop | Installer |
| --- | --- |
| Ubuntu 24.04 or compatible Debian systems with glibc 2.39 or newer | Ubuntu / Debian (`.deb`) |
| Other distributions with [Flatpak](https://flatpak.org/setup/) | Flatpak (`.flatpak`) |

1. Choose your processor and installer on the [download page](https://www.avivarma.ca/harmony-ng/companion/). The files are unsigned previews. **Checksums** and **Release notes** on that page refer to the same build. For an older version, use the checksum file from its own GitHub release.
2. Open the file in your software installer and choose **Install**. On Ubuntu, try **Open With → App Center** for the Debian package. For Flatpak, use a software center with Flatpak support. The first installation may need to download the shared Freedesktop runtime from Flathub.
3. Open **Harmony-NG Companion Preview**. Select a nearby Hub or type its address. Sign in with your Hub account if prompted. You can also select **Try demo**.

These direct downloads update manually. Install a newer file of the same type when available. The Flatpak is distributed by this project through GitHub. It does not add a Companion update repository. Installing both formats can result in duplicate launchers.

## If your desktop will not open the installer

In the download folder, run the command for the file you chose. Use one command only.

| File | Terminal command |
| --- | --- |
| Debian, Intel or AMD | `sudo apt install ./harmony-ng-companion-amd64.deb` |
| Debian, Arm | `sudo apt install ./harmony-ng-companion-arm64.deb` |
| Flatpak, Intel or AMD | `flatpak install --user ./Harmony-NG-Companion-x86_64.flatpak` |
| Flatpak, Arm | `flatpak install --user ./Harmony-NG-Companion-aarch64.flatpak` |

To check the file first, download `SHA256SUMS.txt` into the same folder. Run `sha256sum --ignore-missing -c SHA256SUMS.txt` and check that your filename shows **OK**. With GitHub CLI installed, you can also run `gh attestation verify FILE --repo avias8/harmony-ng` using your downloaded filename in place of `FILE`.

If the launcher has yet to appear, sign out and in again. You can also run `harmony-ng-companion-app` for the Debian version or `flatpak run io.github.avias8.harmonyng.companion` for Flatpak. Add `--preview` to open a simulated Hub.

## Use your Hub

Start an activity, send a device command or view live button presses. Hub administrators can edit device settings and activity sequences. For shortcuts and controls, see [Using Companion](../LINUX.md#use-companion).

The app uses the network to discover and control the Hub. Use plain HTTP only on a trusted network. Choose **Sign in once** for an in-memory session. On a trusted computer, **Sign in and remember** stores a revocable token using the Linux desktop keyring for an identified local Hub. Sign out while connected to request revocation. Forgetting a saved account only removes local access.

Companion does not install firmware, access USB devices or need your SSH owner key. If the Hub still runs Logitech software, review the separate [Setup guide](../LINUX.md) before changing anything.

## Remove Companion

Remove **Harmony-NG Companion Preview** in the software center that installed it. For command-line installs, use `sudo apt remove harmony-ng-companion` or `flatpak uninstall --user io.github.avias8.harmonyng.companion//beta`. This leaves Setup, Hub software and backups in place.
