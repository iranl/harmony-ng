# Boot from a USB stick

A Harmony Hub with U-Boot-NG can run its whole Linux 6.18 system from a USB stick: kernel, root
file system, data and cache. The flash keeps its own system, untouched, and boots whenever the
stick is not there. One stick can hold several systems; one of them is the default.

This is more than [data and cache on a USB stick](../build/kernel6/usb_storage.sh), where the
kernel and the root file system stay on the flash: here nothing of the running system is on the
flash, so a stick system can be any size, any build, and can be thrown away by pulling the stick.

## What you need

- A Hub with U-Boot-NG (`tools/install_kernel6.py --uboot-ng`). A Hub back on the stock firmware
  keeps U-Boot-NG and boots sticks too.
- A USB stick on an **OTG Y cable** or a **powered USB hub** that also powers the Hub: the Hub has
  one micro-USB port, which is then a USB host. Fastboot over USB needs the port back (unplug the
  stick, plug in the PC).
- The images of one build: `harmony-hub-usb.uImage` (`build/build_kernel6.sh` with `BUSYBOX`) and
  `harmony-hub-rootfs.sqfs` (`build/build_rootfs6.sh`).

## Put a system on the stick

From a PC, with the Hub running its flash system and the stick plugged in:

    python tools/install_usb_boot.py <hub> --format /dev/sda --copy-data

`--format` erases the stick (one ext4 file system, label `HARMONYNG`). `--copy-data` starts the
stick system with the flash system's data: Harmony-NG, its settings, Wi-Fi and SSH keys. More
systems: `--system <name>`, and `--default` to boot it. `--list` shows them, `--off` stops booting
from the stick (the systems stay).

On the Hub the same is `/usr/lib/kernel6/usb_boot.sh` (`format`, `install`, `default`, `off`,
`list`, `update`).

## Updates

A stick system takes updates of Harmony-NG's programs as the flash system does (they go to its
`data/upper`). An update with a new Linux 6.18 system stops before it changes anything and says
so: the stick runs the USB kernel, and the flash is read-only. Put the new build on the stick
with `tools/install_usb_boot.py` or `usb_boot.sh update <name> <rootfs.sqfs> [<uImage>]`.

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

No stick, no `boot.env`, no kernel: the flash boots. A stick system that does not reach a healthy
boot is not tried again: the next start boots the flash, and the 8th failed start in a row after
that (`bootlimit` 7) goes to fastboot (amber), as before. Pair at power on still starts fastboot.

## The stick

    /harmony/boot.env                  hng_system=<name>
    /harmony/<name>/uImage             harmony-hub-usb.uImage
    /harmony/<name>/rootfs.sqfs        the root file system of the same build
    /harmony/<name>/rootfs.sqfs.new    an update, in place at the next boot
    /harmony/<name>/data/upper, work   the overlay's writable layer
    /harmony/<name>/cache/             /cache

A factory reset of a stick system (`cache/kernel6/factory-reset`) empties its `data/` and keeps
the Bluetooth PSKEY files, which `install` copies from the flash system (they are in no image).
