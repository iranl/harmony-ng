# Kernel module packages (Linux 6.18 system)

Version 0.2, 2026-12-11. Design of the drivers a Hub downloads only when it needs them.

The 4 MB root partition of the Linux 6.18 system holds the root file system (`build/build_rootfs6.sh`).
Most Hubs never use a USB device in host mode, but every Hub carried the drivers for USB sticks and
USB Wi-Fi adapters, with `mke2fs` and the adapters' firmware: about 1 MB of the image. They are now
**kernel module packages**: tarballs published with each release, which the Hub fetches over its
update path, checks against the signed release manifest and unpacks to the data partition.

## 1. Groups

| Group | Contents | Root image | Package (gzip) | Decision |
| --- | --- | --- | --- | --- |
| USB storage | `usb-storage`, `sd_mod`, `ext4` with `scsi_mod`, `scsi_common`, `bsg`, `jbd2`, `mbcache`; `mke2fs` | -548 KB | `usb-storage`, 741 KB | **package** |
| USB Wi-Fi | `mt76x0u`, `mt76x2u`, `rtw88_8821cu`/`8821au`/`8812au`/`8822bu` with the `mt76` and `rtw88` cores; the adapters' firmware | -468 KB | `usb-wifi`, 608 KB | **package** |
| USB Bluetooth | `btusb` with `btintel`, `btbcm`: a USB Bluetooth adapter next to the CSR chip (docs/API.md 6.10) | none (new) | `usb-bluetooth` | **package** |
| USB Ethernet | `asix`, `ax88179_178a`, `cdc_ether`, `cdc_ncm`, `dm9601`, `r8152`, `rtl8150`, `smsc95xx` with `usbnet` and `mii` | -96 KB | (138 KB) | **kept** |
| FAT | `vfat`, `nls_cp437`, `nls_iso8859-1` | -36 KB | none | **dropped**: nothing mounts FAT |

Measured on one kernel build, the image with each change alone (`mksquashfs` xz, see the commit
that splits the list). Both packages together: 3 842 048 bytes (`origin/main`) to 2 768 896, the
free part of the 4 MB root partition from 344 KB to 1392 KB.

USB Ethernet stays in the image: a USB Ethernet adapter can be the Hub's only network (a Hub without
Wi-Fi, a Pro 2400 moved to a new network), and a package needs a network to arrive. 96 KB does not
justify that trap. `regulatory.db` stays in the image as well: the built-in Wi-Fi reads it.

The module lists: `build/kernel6/modules.list` (the image), `build/kernel6/packages.list`
(`<package> <module>`). `build/build_kernel6.sh` adds each one's dependencies (`modules.dep`):
a dependency of the image's modules stays in the image, a module two packages need goes to the
image (with a warning).

## 2. Format

`kernel6/pkg/<name>.tar.gz`, built by `build/build_rootfs6.sh` (reproducible: sorted, owner 0,
`SOURCE_DATE_EPOCH`, `gzip -n`):

```
PACKAGE            name=usb-wifi  build=5d939b7ffad8d448  kernel=6.18.x  platform=v4
modules/kernel/... the modules, at their /lib/modules/<release>/ paths
bin/mke2fs         (usb-storage)
firmware/...       (usb-wifi: mediatek/, rtw88/)
```

On the Hub: `/cache/kernel6/pkg/<build>/<name>/`, with `.sha256` (the tarball's checksum as the
manifest gave it). `/cache` is the data partition's cache folder (JFFS2 on flash), also on a Hub
whose data are on a USB stick: init binds the flash's `/cache` for `usb_storage.sh boot`.

## 3. Build id

A package fits only the kernel it was built with: `TRIM_UNUSED_KSYMS` (#442) exports only the
symbols the built modules use, and modules have no symbol versions. `build/build_kernel6.sh` names
each kernel build by the first 16 hex digits of the SHA-256 of its `vmlinux.bin` (`kbuild-id`).
The root file system carries it in `/usr/lib/kernel6/kpkg.build`, each package in `PACKAGE`, and
the Hub keeps packages under that name: the root file system of another build sees none of them.
`/usr/lib/kernel6/kpkg.index` lists `<package> <module>`; the image's `modules.dep` and
`modules.alias` cover the package modules as well, so `modprobe.sh` and the alias look-up in
`rc.sh` work unchanged and find a package module where it is installed.

`kernel6/pkg/*.tar.gz` are ordinary entries of the signed manifest (SHA-256 per file), and the build
in the verified tarball's `PACKAGE` must equal the Hub's. `kernel6/kbuild-id` is one too: the Hub
compares its SHA-256 with that of its own build id, so it knows from the manifest alone whether a
release has its kernel build, without a download.

## 4. Published

`build/build_rootfs6.sh` writes `build/output/kernel6/kpkg/<name>.tar.gz` with the root file system.
`scripts/publish_ota.py` adds them under `kernel6/pkg/`, and `kernel6/kbuild-id`, whenever it ships
the root file system (stable, beta, the dev builds of `build/ci_build_all.sh`;
`scripts/publish_dev_ota.py` allows these names, optional). Every package of `kpkg/index` must be
there and name that build, or nothing is published: a Hub takes a release without a package as one
whose root file system has the drivers. The release workflow puts the packages, `kpkg/index` and
`kbuild-id` in `kernel6/` of the release bundle for `tools/install_kernel6.py`.

## 5. Install

`update.sh kpkg-install <name>` (the web API runs it in the background):

1. one at a time with an update (`/tmp/ota_update.lock`);
2. the release of the running system (`kpkg_find`): the source in use, the one of the last check,
   and the official branches of both channels and both platforms, in that order. The first whose
   verified manifest (`hub_util ota-verify`) has the Hub's platform and kernel build (3.) is used.
   An apply moves between these branches (a full release is only on the stable one), so the
   configured one alone does not always hold the Hub's release. A token goes only to the source it
   was given for; nothing stores one, so a private source that needs a token serves packages only
   with an update;
3. none has that build: `update_required` (exit 4) when a source this Hub updates from has a newer
   version (the next update then brings the package; the web UI offers it as one click). Else
   (a local build, an older release) exit 1 with the reason: an update would change nothing;
4. room: the tarball's size from the manifest × 1.25 + 32 KB, plus the 4 erase blocks the data
   partition keeps free (`install_room_check`);
5. RAM: the download stays in `/tmp` (tmpfs) until it is unpacked, so `/tmp` and `MemAvailable`
   must have its size and 1 MB more;
6. the package downloaded (`download_retry`), its SHA-256 checked against the manifest, and its
   `PACKAGE`: name, platform and build;
7. unpacked to `.<name>.new`, then renamed over the installed one.

The name goes to `/cache/kernel6/kpkg-wanted`, so that updates bring the package along (8.), until
`kpkg-remove`. `kpkg-remove <name>` refuses `usb-storage` while the data are on a stick, `usb-wifi`
while the adapter switch is on, `usb-bluetooth` while `bt_adapters.json` names an adapter besides
`default`, and a package whose module is loaded; both web UIs offer it for a
package nothing uses. `kpkg-status` lists them.

### 5.1 Automatic installs

The user never has to install a package by hand:

- **USB Wi-Fi switch turned on** (`POST /api/ethernet-save`): the daemon starts `kpkg-install
  usb-wifi` in the background (the job `kernel_pkg`, state in `GET /api/kernel-packages`).
- **An adapter found at boot without the package** (the switch on, the install had failed, for
  example without a network): `rc.sh` starts one `kpkg-install usb-wifi` once a default route is
  up (at most 3 minutes), as the same job. The adapter is taken at the next restart.
- **A USB Bluetooth adapter in `bt_adapters.json` without the package** (API.md 6.10): the same with
  `usb-bluetooth`. When both are missing, the one job installs them in turn.
- **USB storage set-up**: `usb_storage.sh scan` and `setup` install the package first.
- **Rescue boot of a stick Hub without the package**: `rc.sh` installs it and restarts onto the
  stick; when the update source holds a newer system, it runs the update instead, which brings the
  package and restarts. It runs the root image's own `update.sh` and `hub_util`
  (`/usr/lib/kernel6`): in the rescue `/data` is the flash's copy from the day the data moved to the
  stick, and its `update.sh` may not know packages. While programs of a crossing between platforms
  still wait for the stick (`/cache/kernel6/stage`), no update runs in the rescue: it would install
  into that copy and drop the waiting ones. `tools/install_kernel6.py` then installs a release with
  its packages from a PC. The downloads use the flash copy's `hub_fetch`: after a crossing that is a
  program of the old platform, whose clock reads wrong on the new C library, so its certificate check
  fails and each file is fetched a second time without it. The release signature decides either way.

## 6. Load

- `modprobe.sh`: a module not under `/lib/modules` is looked up in `kpkg.index` and loaded from the
  package of the running build. A missing one: nothing of the chain is loaded, the message names the
  package and the command.
- `rc.sh`: with a `usb-wifi` package the firmware path is a folder of links (`/var/volatile/firmware`)
  to the image's and the packages' firmware. It removes the packages of other builds, but not while
  a root file system is staged (they may be that system's).
- `usb_storage.sh`: `mke2fs` from the package; `status` reports `package=builtin|installed|missing`.

## 7. When a package is missing

- **USB Wi-Fi**: an adapter at boot without the package: `rc.sh` keeps the built-in Wi-Fi, notes
  the driver (`/tmp/harmony_usb_wifi_pkg_missing`) and installs the package (5.1);
  `GET /api/kernel-packages` reports it `needed` (`reason: adapter`), then `restart_needed`.
- **USB Bluetooth**: `bt_adapters.json` names an adapter besides `default` and the package is not
  there: `rc.sh` notes it (`/tmp/harmony_usb_bt_pkg_missing`) and installs it (5.1);
  `GET /api/kernel-packages` reports it `needed` (`reason: bt-adapter`), then `restart_needed`.
- **USB storage, set up**: `usb_storage.sh boot` cannot mount the stick: the Hub starts in rescue mode
  (Wi-Fi, SSH) with `/cache/kernel6/usb-pkg-missing`, and installs it (5.1). If that fails: the hint
  names the command and `tools/install_kernel6.py`.
- **USB storage, not set up**: `scan` and `setup` install it first; without a network they stop
  with the command to install it.

## 8. Kernel updates

An update replaces the root file system (and the kernel) with another build. `update.sh` gets the
new build's packages **before** it writes the kernel:

- **required** (`kpkg_required`): `usb-storage` when the data are on a stick, `usb-wifi` while the
  adapter switch is on (also in the first update from an image that has every driver). They count in
  the room check with the root file system and are stored in `/cache/kernel6/pkg/<new build>/`
  right after it, before anything is installed (`kernel6_fetch`). One that cannot be fetched or
  stored stops the update with nothing changed — except `usb-wifi`, which can be deferred past the
  restart (`kpkg_pre_reboot_required`) when the Hub starts a 2.4 GHz scan (`wpa_cli -i ath0 scan
  TYPE=ONLY freq=2412-2484`, decided once per update) and sees an active stored SSID on 2.4 GHz
  (from that scan or the last 3 minutes, so built-in `ath9k` can connect after reboot while `rc.sh`
  installs `usb-wifi` for the following restart);
- **the others** (installed, except `usb-storage` when not on a stick, or in `kpkg-wanted`, and
  nothing uses them now — plus a deferred `usb-wifi`, and `usb-bluetooth` also with an adapter in
  `bt_adapters.json`: without it the adapter waits for the install after the restart): after the
  install, when there is room and
  RAM (`kpkg_bring_optional`). One that cannot come is named in the log, and never stops an update
  (`usb_storage.sh disable` removes `usb-storage` from `kpkg-wanted`). A refusal for lack of room
  names them with the command to remove them;
- a package the new release does not publish is skipped: its root file system has those drivers;
- every package must have the release's platform and kernel build, whatever its file says;
- `rootfs.sqfs.kpkg` records the staged root file system whose packages are there. After a failed
  kernel write the packages stay: the retry finds them by their SHA-256 and neither fetches nor
  counts them again. Another release's update, or the next boot, removes them.

**Transition**: the first update to a release with packages is applied by the installed `update.sh`
of the older release, which does not know packages. The new `safe_reboot.sh` (taken from the new
bundle, as the transition hook) runs the new `update.sh kpkg-sync` before the restart. It finds the
release by the staged root file system, on the same sources as an install (5.): the crossing from
v4 to v4-time64, or a beta Hub that took a full release, staged one that the Hub's own branch does
not have. When that fails and the Hub's data are on a stick, or a USB adapter is its Wi-Fi without
a reachable 2.4 GHz fallback SSID, the Hub does **not** restart: the old system runs on, the
services start again, and the web UI shows the reason as the update's error. The next restart tries
again (`safe_reboot.sh --force` restarts anyway).

`tools/install_kernel6.py` does the same for an update over SSH: it pushes the packages the Hub uses
from `kernel6/kpkg/` before it writes the kernel. `kpkg/index` tells which packages the build has: one
that the Hub uses and that is not in the folder, one of another kernel build, or images without an
index (an incomplete copy, or a build from before the packages) are refused before anything is
changed. `--force` goes on without them.

## 9. Flash room

The data partition is about 10 MB (JFFS2, zlib): `usb-storage` takes about 950 KB of it, `usb-wifi`
about 790 KB (estimate as above; the tarballs are 741 and 608 KB). During an update the packages of
both builds exist until the first boot of the new system removes the old ones (except a deferred
`usb-wifi`, which is installed after that boot). `install_room_check` refuses an install or update
that would leave fewer than 4 free erase blocks.

## 10. RAM

The project rule: no change adds more than 100 KB of RAM per 100 KB of flash it saves (here about
1 MB of flash saved). The package path keeps nothing resident:

- no daemon: an install is one `update.sh` run (the API's background job, or `rc.sh`'s one-shot
  job that waits at most 3 minutes for a route), which ends with it;
- the download sits in `/tmp` (tmpfs) only until it is unpacked to flash (at most about 760 KB for
  `usb-storage`), checked against the free RAM first, one package at a time. In an update the
  required ones are fetched when the root file system image (2.7 MB) has left `/tmp` and stored
  before the bundle comes, so they do not raise its peak. The others are fetched after the
  install, beside the kernel image and the unpacked bundle, and only when the RAM is free;
- `/var/volatile/firmware` holds only symbolic links (a few KB of tmpfs), and only with the
  `usb-wifi` package;
- module code in RAM is the same as before: a driver takes RAM only when it is loaded.

## 11. Web UI and API

- `GET /api/kernel-packages`: `build`, `packages` (`name`, `installed`, `needed`, `used`, `reason`,
  `driver`, `restart_needed`), `busy`, `failed`, `update_required`, `message`.
- `POST /api/kernel-packages` `{"action": "install"|"remove", "name": ...}`: 202, follow `busy`.
- `POST /api/ethernet-save`: `package_install` when the adapter switch started the install.
- `GET /api/usb-storage`: `package` (`installed`, `missing`, `builtin`), `update_required`.

See [API.md](API.md#get-apikernel-packages). Web UIs: the legacy UI (`android-app/`) shows the
state under the USB Wi-Fi adapter switch (Network) and on the USB storage card (System), with
Install (a failed automatic install), Remove (nothing uses it) and Update the Hub (`update_required`). The new UI
(`app/ui`) has a Drivers list on its Network and System settings pages.

## 12. Open points

- A Hub on an older release than its update source installs packages through an update (5.).
- USB Ethernet as a package: possible with the same mechanism (`packages.list` only), not done (1.).
- Adapters are looked for at boot only (as before): a hot-plugged adapter is taken, and its
  package installed, at the next restart.
