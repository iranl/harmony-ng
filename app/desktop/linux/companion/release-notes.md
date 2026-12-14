**Use your computer as a Harmony remote.** Companion $version controls activities and devices on a Hub already running Harmony-NG. Try the built-in demo without hardware.

If you installed the [combined Linux preview](https://github.com/$repo/releases/tag/linux-preview-1), you already have Companion. These standalone packages leave Setup, firmware, owner keys and USB rules alone.

## Download one file

Choose your processor on the [Companion download page](https://www.avivarma.ca/harmony-ng/companion/) or use the links below.

| Linux desktop | Intel or AMD · x86-64 | 64-bit Arm · ARM64 |
| --- | --- | --- |
| Ubuntu 24.04 and compatible Debian systems | [Download .deb](https://github.com/$repo/releases/download/$tag/harmony-ng-companion-amd64.deb) | [Download .deb](https://github.com/$repo/releases/download/$tag/harmony-ng-companion-arm64.deb) |
| Desktops with [Flatpak](https://flatpak.org/setup/) | [Download .flatpak](https://github.com/$repo/releases/download/$tag/Harmony-NG-Companion-x86_64.flatpak) | [Download .flatpak](https://github.com/$repo/releases/download/$tag/Harmony-NG-Companion-aarch64.flatpak) |

1. Choose your processor. Most PCs use Intel or AMD. If unsure, check `uname -m` for `x86_64` or `aarch64`.
2. Open the file in your software installer and choose **Install**. On Ubuntu, use the Debian package in App Center. A Flatpak installation may download the shared Freedesktop runtime from Flathub.
3. Open **Harmony-NG Companion Preview** from the applications menu. Choose a nearby Hub, enter its address or select **Try demo**. If GNOME Software’s **Open** button fails after a Flatpak install, use the applications menu.

Both builds use X11 or Wayland and need a working Vulkan driver. The Debian package requires glibc 2.39 or later. These preview downloads update manually. Install a newer file in the same format when available.

[Install and removal instructions](https://github.com/$repo/blob/$tag/app/desktop/linux/companion/README.md) · [Report an issue](https://github.com/$repo/issues)

![Companion controlling the Movie night demo](https://raw.githubusercontent.com/$repo/aaeb28c146ca758708e77f34c6983f1fa38a126a/.github/images/linux-companion.png)

## Verify your download

The packages are unsigned. GitHub build attestations cover each installer and the checksum file. Download [SHA256SUMS.txt](https://github.com/$repo/releases/download/$tag/SHA256SUMS.txt) alongside your file, run `sha256sum --ignore-missing -c SHA256SUMS.txt` and confirm your filename shows **OK**. To verify build provenance with GitHub CLI, replace `FILE` with the downloaded filename.

```sh
gh attestation verify FILE --repo $repo --source-digest $sha --source-ref refs/tags/$tag
```

[Native builds and tests](https://github.com/$repo/actions/runs/$run) · [Source](https://github.com/$repo/tree/$sha/app/desktop) · [Build instructions](https://github.com/$repo/blob/$sha/app/desktop/README.md#linux)

The graphical tests used a simulated Hub and a local HTTP and WebSocket test server. Real Hub operation still needs user feedback. Use plain HTTP only on a trusted network. Omit private addresses, credentials and keys from public issues.
