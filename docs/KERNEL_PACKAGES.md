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

A package fits only the kernel it was built with: `TRIM_UNUSED_KSYMS` (PR 1) exports only the
symbols the built modules use, and modules have no symbol versions. `build/build_kernel6.sh` names
each kernel build by the first 16 hex digits of the SHA-256 of its `vmlinux.bin` (`kbuild-id`).
The root file system carries it in `/usr/lib/kernel6/kpkg.build`, each package in `PACKAGE`, and
the Hub keeps packages under that name: the root file system of another build sees none of them.
`/usr/lib/kernel6/kpkg.index` lists `<package> <module>`; the image's `modules.dep` and
`modules.alias` cover the package modules as well, so `modprobe.sh` and the alias look-up in
`rc.sh` work unchanged and find a package module where it is installed.

No new manifest field: `kernel6/pkg/*.tar.gz` are ordinary entries of the signed manifest
(SHA-256 per file), and the build in the verified tarball's `PACKAGE` must equal the Hub's.

## 4. Published

`build/build_rootfs6.sh` writes `build/output/kernel6/kpkg/<name>.tar.gz` with the root file system.
`scripts/publish_ota.py` adds them under `kernel6/pkg/` whenever it ships the root file system
(stable, beta, the dev builds of `build/ci_build_all.sh`; `scripts/publish_dev_ota.py` allows the
two names, optional). The release workflow puts them in `kernel6/kpkg/` of the release bundle for
`tools/install_kernel6.py`.

## 5. Install

`update.sh kpkg-install <name>` (the web API runs it in the background):

1. one at a time with an update (`/tmp/ota_update.lock`);
2. the update source's manifest, verified (`hub_util ota-verify`), and its platform;
3. the package downloaded (`download_retry`), its SHA-256 checked against the manifest;
4. its `PACKAGE`: platform and build must be the Hub's. Another build: the update source holds a
   newer system; exit 4 (`update_required`), the package stays wanted and the next update
   installs it with the new system (the web UI offers that update as one click);
5. RAM: the download stays in `/tmp` (tmpfs) until it is unpacked, so it must fit there with
   1 MB to spare (the size from the signed manifest);
6. room: the tarball's size × 1.25 + 32 KB, plus the 4 erase blocks the data partition keeps free
   (`install_room_check`);
7. unpacked to `.<name>.new`, then renamed over the installed one.

The name goes to `/cache/kernel6/kpkg-wanted`: a package once asked for stays wanted until
`kpkg-remove`. `kpkg-remove <name>` refuses `usb-storage` while the data are on a stick, `usb-wifi`
while the adapter switch is on, and a package whose module is loaded. `kpkg-status` lists them.

### 5.1 Automatic installs

The user never has to install a package by hand:

- **USB Wi-Fi switch turned on** (`POST /api/ethernet-save`): the daemon starts `kpkg-install
  usb-wifi` in the background (the job `kernel_pkg`, state in `GET /api/kernel-packages`).
- **An adapter found at boot without the package** (the switch on, the install had failed, for
  example without a network): `rc.sh` starts one `kpkg-install usb-wifi` once a default route is
  up (at most 3 minutes), as the same job. The adapter is taken at the next restart.
- **USB storage set-up**: `usb_storage.sh scan` and `setup` install the package first.
- **Rescue boot of a stick Hub without the package**: `rc.sh` installs it and restarts onto the
  stick; when the update source holds a newer system, it runs the update instead, which brings the
  package and restarts.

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
- **USB storage, set up**: `usb_storage.sh boot` cannot mount the stick: the Hub starts in rescue mode
  (Wi-Fi, SSH) with `/cache/kernel6/usb-pkg-missing`, and installs it (5.1). If that fails: the hint
  names the command and `tools/install_kernel6.py`.
- **USB storage, not set up**: `scan` and `setup` install it first; without a network they stop
  with the command to install it.

## 8. Kernel updates

An update replaces the root file system (and the kernel) with another build. `update.sh` fetches the
new build's packages **before** it writes the kernel (`kernel6_fetch`):

- which: the packages installed now, those in `kpkg-wanted`, `usb-storage` when the data are on a
  stick, and `usb-wifi` while the adapter switch is on (also the first update from an image that
  has every driver);
- they count in the room check (one partition: the root file system and the packages);
- stored in `/cache/kernel6/pkg/<new build>/` after the root file system is staged
  (`apply_kernel6`); `rootfs.sqfs.kpkg` records the staged root file system they belong to;
- every one is required: one that cannot be fetched or stored, and the system is not updated
  (no kernel written, the staged root file system removed), with the reason. So no update leaves
  a Hub without a feature it had. A package the new release does not publish at all is skipped:
  its root file system has those drivers.

**Transition**: the first update to a release with packages is applied by the installed `update.sh`
of the older release, which does not know packages. The new `safe_reboot.sh` (taken from the new
bundle, as the transition hook) runs the new `update.sh kpkg-sync` before the restart: it finds the
staged root file system, checks it against the manifest and stores the packages. If that still
fails on a stick Hub, the rescue boot of 7. fetches the package.

`tools/install_kernel6.py` does the same for an update over SSH: it pushes the wanted packages of the
bundle's `kernel6/kpkg/` before it writes the kernel. Any failure removes the staged root file
system and writes nothing; images copied without their `kpkg/` are refused when the Hub uses
packages.

## 9. Flash room

The data partition is about 10 MB (JFFS2, zlib): `usb-storage` takes about 950 KB of it, `usb-wifi`
about 790 KB (estimate as above; the tarballs are 741 and 608 KB). During an update the packages of
both builds exist until the first boot of the new system removes the old ones. `install_room_check`
refuses an install or update that would leave fewer than 4 free erase blocks.

## 10. RAM

The project rule: no change adds more than 100 KB of RAM per 100 KB of flash it saves (here about
1 MB of flash saved). The package path keeps nothing resident:

- no daemon: an install is one `update.sh` run (the API's background job, or `rc.sh`'s one-shot
  job that waits at most 3 minutes for a route), which ends with it;
- the download sits in `/tmp` (tmpfs) only until it is unpacked to flash (at most about 760 KB for
  `usb-storage`), checked against the free RAM first; during an update the packages join the
  root file system image in `/tmp` (2.7 MB now, 3.8 MB before the split), so the peak stays below
  what the image alone took before;
- `/var/volatile/firmware` holds only symbolic links (a few KB of tmpfs), and only with the
  `usb-wifi` package;
- module code in RAM is the same as before: a driver takes RAM only when it is loaded.

## 11. Web UI and API

- `GET /api/kernel-packages`: `build`, `packages` (`name`, `installed`, `needed`, `reason`,
  `driver`, `restart_needed`), `busy`, `failed`, `update_required`, `message`.
- `POST /api/kernel-packages` `{"action": "install"|"remove", "name": ...}`: 202, follow `busy`.
- `POST /api/ethernet-save`: `package_install` when the adapter switch started the install.
- `GET /api/usb-storage`: `package` (`installed`, `missing`, `builtin`), `update_required`.

See [API.md](API.md#get-apikernel-packages). Web UIs: the legacy UI (`android-app/`) shows the
state under the USB Wi-Fi adapter switch (Network) and on the USB storage card (System), with
Install (a failed automatic install) and Update the Hub (`update_required`). The new UI
(`app/ui`) has a Drivers list on its Network and System settings pages.

## 12. Open points

- A Hub on an older release than its update source installs packages through an update (5.).
- USB Ethernet as a package: possible with the same mechanism (`packages.list` only), not done (1.).
- Adapters are looked for at boot only (as before): a hot-plugged adapter is taken, and its
  package installed, at the next restart.
