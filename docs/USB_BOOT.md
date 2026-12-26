# Boot from a USB stick

A Harmony Hub with U-Boot-NG can run its whole Linux 6.18 system from a USB stick: kernel, root
file system, data and cache. The flash keeps its own system, untouched, and boots whenever the
stick is not there. One stick can hold several systems; one of them is the default.

This is more than [data and cache on a USB stick](../build/kernel6/usb_storage.sh), where the
kernel and the root file system stay on the flash: here nothing of the running system is on the
flash, so a stick system can be any size, any build, and can be thrown away by pulling the stick.

## What you need

- A Hub with U-Boot-NG (`tools/install_kernel6.py --uboot-ng`). A Hub back on the stock firmware
  keeps U-Boot-NG and boots sticks too, but reliably only at the first start after a power cut: the
  stock system never marks a healthy boot (see [How it boots](#how-it-boots)).
- A USB stick on an **OTG Y cable** or a **powered USB hub** that also powers the Hub: the Hub has
  one micro-USB port, which is then a USB host. Fastboot over USB needs the port back (unplug the
  stick, plug in the PC).
- The images of one build: `harmony-hub-usb.uImage` (`build/build_kernel6.sh` with `BUSYBOX`) and
  `harmony-hub-rootfs.sqfs` (`build/build_rootfs6.sh`), or `kernel6/` of a release bundle, which
  has both and `tools/install_usb_boot.py`.

## Put a system on the stick

From a PC, with the Hub running its flash system and the stick plugged in:

    python tools/install_usb_boot.py <hub> --format /dev/sda --copy-data

`--format` erases the stick (one ext4 file system, label `HARMONYNG`). `--copy-data` starts the
stick system with the flash system's data: Harmony-NG, its settings, Wi-Fi and SSH keys; without
it the stick system has none of them (no Wi-Fi: Ethernet or the USB network then). More systems:
`--system <name>` (1 to 32 letters, digits, `.`, `_`, `-`, not starting with a dot), and
`--default` to boot it. `--list` shows them, `--off` stops booting from the stick (the systems
stay, and a system installed later does not turn it on again: `--use <name>` does).

A system that is on the stick already is not installed again, as that would erase its data:
`--update` puts a new build on it and keeps its data, `--replace` starts it anew. A new system is
built aside and takes the name only when it is complete.

On the Hub the same is `/usr/lib/kernel6/usb_boot.sh` (`format`, `install`, `default`, `off`,
`list`, `update`).

## Updates

A stick system takes software updates as the flash system does, the Linux 6.18 system included:
the programs go to its `data/upper`, and the USB kernel (`kernel6/harmony-hub-usb.uImage` of the
release) and the root file system go to its folder on the stick. Nothing is written to the flash.
Both are copied beside the running ones first. Then the new root becomes `rootfs.sqfs.new` with the tag of its kernel
(`rootfs.sqfs.new.kernel`), then the new kernel takes the place of `uImage`. At the next boot
`usb_root.sh` puts the new root in place, but only under the kernel of its tag: an update cut
between the two steps boots the old kernel with the old root, and offers the update again. A
release from before the USB kernel was published updates only the programs when it has the
kernel build the stick runs, and stops for another build.

A root that still waits for its boot (two updates without a restart in between) is put in place
before the next update starts.

Before an update of the **flash** system, pull the stick or turn it off
(`tools/install_usb_boot.py <hub> --off`): the restart at the end of the update otherwise boots the
stick's default system, and the flash's new root file system waits for the next boot of the flash.

From a PC: `tools/install_usb_boot.py <hub> --update` (`kernel6/` of the release bundle), or on
the Hub `usb_boot.sh update <name> <rootfs.sqfs> [<uImage>]`. `tools/install_kernel6.py` writes
the flash only, and stops at once on a stick system.

## How it boots

1. The stock U-Boot starts U-Boot-NG, as always.
2. On the first try after a healthy boot, U-Boot-NG starts USB host mode and reads
   `/harmony/boot.env` (`hng_system=<name>`) from the stick: the whole disk, or partition 1 or 2.
3. It boots `/harmony/<name>/uImage` with `harmony.usb=<name>`, and gives Linux the flash
   **read-only** (one `flash` partition and `mfg` for the factory data: MAC, Wi-Fi calibration).
4. The kernel's init runs `usb_root.sh` from the image: the USB and storage drivers, host mode,
   the stick on `/usb`, `/harmony/<name>/rootfs.sqfs` on `/rom`. `data/upper` on the stick is the
   overlay's writable layer, `cache/` is `/cache`.
5. A healthy boot (network and SSH up) resets U-Boot-NG's boot count, as on the flash.

No stick, no `boot.env`, no kernel: the flash boots. U-Boot-NG tries the stick only at the first
start after a healthy boot or a power cut (its boot count is in RAM). A stick system that does not
reach a healthy boot is not tried at the next start: the flash boots. In a row of starts without a
healthy boot, the stick is start 1, the flash starts 2 to 7, and start 8 goes to fastboot (amber),
as before (`bootlimit` 7). Pair at power on still starts fastboot.

A stick system that never comes up is therefore tried again after each healthy boot of the flash
system (Linux 6.18) and after each power cut (unplugging the Hub). The way out is to pull the
stick, or `--off`. The stock firmware never marks a healthy boot: under it, the stick is tried
after a power cut, and its starts never lead to fastboot. It does not reserve the RAM that holds the
boot count either: once it has used that RAM (after a longer uptime), the count starts over, and the
next restart tries the stick once more.

## The stick

    /harmony/boot.env                  hng_system=<name>
    /harmony/<name>/uImage             harmony-hub-usb.uImage
    /harmony/<name>/rootfs.sqfs        the root file system of the same build
    /harmony/<name>/rootfs.sqfs.new    an update, in place at the next boot
    /harmony/<name>/rootfs.sqfs.new.kernel  the kernel it goes with (uImage header data CRC)
    /harmony/<name>/data/upper, work   the overlay's writable layer
    /harmony/<name>/cache/             /cache

A factory reset of a stick system: on it, `touch /cache/kernel6/factory-reset`, then restart
(`/data/harmony/safe_reboot.sh`). The next boot empties its `data/` and keeps the Bluetooth
PSKEY files, which `install` copies from the flash system (they are in no image); a power cut
during the reset leaves them in `pskeys-keep`, and the next boot finishes it.
