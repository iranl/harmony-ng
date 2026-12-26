# Harmony Hub: Offline Recovery and Unbrick Guide

How to get a Hub working again that is out of reach, keeps restarting or does not start, without the
Logitech cloud, the MyHarmony program or the Harmony app.

This guide is for Hubs on the **Linux 6.18 system** (Harmony-NG 4). For a Hub that still runs the
stock Logitech kernel (2.6.31), with or without Harmony-NG 3.x, use [Appendix A](#appendix-a-hubs-on-the-stock-kernel-2631).
For the screen remotes, see [section 8](#8-screen-remotes).

> [!IMPORTANT]
> Start with the first step that fits, and go on only when it does not help. **Do not open the Hub
> before you have tried the hardware factory reset.** You only need the serial console if the kernel
> does not start, you cannot log in, or a Pro 2400 was reset.

## 1. Which way back?

| What you see | What to do |
|---|---|
| The Hub has USB recovery (U-Boot-NG, installed with `--uboot-ng`) and does not start, or a kernel write was cut | Hold Pair while you plug the Hub into a computer over USB (the light turns amber), then the installer app's **Repair**. A Hub that keeps restarting by itself gets there on its own after seven tries. No serial console, and no factory reset: Pair starts USB recovery instead. A Hub Pro 2400 is repaired over the network. |
| The Hub runs, but is not on your network (new router, changed password) | Set the Wi-Fi over USB: [ETHERNET_AND_NETWORK_SETUP.md](ETHERNET_AND_NETWORK_SETUP.md), section 5. Nothing is erased. |
| The web UI is gone | Log in over SSH and deploy again ([section 2, step 4](#2-emergency-boot-ssh-without-harmony-ng)) |
| No SSH either, or the Hub keeps restarting | Wait for the emergency boot and log in over SSH: [section 2](#2-emergency-boot-ssh-without-harmony-ng) |
| The emergency boot did not help, a lost SSH key, or a broken configuration | Hardware factory reset: [section 3](#3-hardware-factory-reset), then [section 4](#4-after-the-reset) |
| A kernel installation or update was cut, or the light and USB stay dead and the reset does nothing | Recovery over the serial console: [section 6](#6-recover-a-hub-whose-kernel-does-not-start) |
| You want the Logitech firmware back | `tools/rollback_kernel6.py`: [section 4](#option-b-back-to-the-stock-firmware) |

What is where in the Hub's 16 MB flash explains what a reset can repair:

| Partition | Contents | Factory reset |
|---|---|---|
| U-Boot | Boot loader; Harmony-NG never writes it | kept |
| `kernel`, `kernel2` | One Linux 6.18 kernel image over both | **kept, so a broken kernel stays broken** |
| `root` | Read-only root file system of the 6.18 system | kept |
| `data` | `/data` and `/cache`: Harmony-NG, its configuration, Wi-Fi, SSH keys | erased (the Bluetooth chip's stock files are kept) |
| `mfg` | The Hub's own identity and calibration data | kept |

The switch to 6.18 replaced the Logitech kernel and root file system. A factory reset of a 6.18 Hub
therefore does **not** bring the Logitech firmware back; only the backup made at the switch does.

Run the commands below from the unpacked Hub release bundle, or from a git checkout. Where the two
differ, the text says so. `tools/uboot_catch.py` is not in the bundle: run it from a git checkout.
`tools/set_wifi_usb.py` and `tools/root_hub_lan.py` are in the bundle from the first release after
v4.0.0; with an older bundle, download them from `main` into the bundle's `tools/` folder.

---

## 2. Emergency boot: SSH without Harmony-NG

The Hub counts its boots, and sets the count back to 0 once it has stayed up for 5 minutes. After 5
boots in a row that did not, the next one is an **emergency boot**: only Wi-Fi, the USB network and SSH
start, none of the Harmony-NG services. Let a Hub that restarts by itself go on until it stays up; one that
hangs can be unplugged and plugged in again until then.

1. Connect the Hub's micro-USB port to your computer with a data cable, or use its usual Wi-Fi address.
2. Log in: `ssh root@<HUB_IP>`, or over USB `ssh root@192.168.7.1`. Use your usual key
   (`-i ~/.ssh/harmony_owner_ed25519`).
3. `cat /tmp/emergency_recovery.log` confirms the emergency boot.
4. From the computer, save what is there and install Harmony-NG again:

   ```bash
   python tools/backup_hub.py <HUB_IP>
   python deploy_hub.py <HUB_IP>          # git checkout: python build/deploy_hub.py <HUB_IP>
   ```

The two boots after an emergency boot are normal tries again. If the Hub also has no network, set the
Wi-Fi over USB; that works in an emergency boot too, unless you turned the USB setup off.

---

## 3. Hardware factory reset

> [!NOTE]
> On a Hub with USB recovery (U-Boot-NG), Pair held at power on starts USB recovery (fastboot,
> amber light), not this reset. The Linux 6.18 system has no software factory reset to use
> instead: over SSH, `touch /cache/kernel6/factory-reset`, then restart the Hub
> (`/data/harmony/safe_reboot.sh`); the next boot empties the data partition as described below.
> Or use the installer app's repair.

If the web UI still opens, download a backup from it first (web app: **Settings**, **Backup**; legacy web UI: **Backup & Restore**): the reset erases
everything.

This erases the whole `data` partition: Harmony-NG, devices, activities, accounts, plugins, Wi-Fi and
SSH keys (only the Bluetooth chip's stock files are kept). The Linux 6.18 system stays. Data you
moved to a USB stick stays on the stick.

> [!WARNING]
> **Harmony Pro 2400:** read [section 7](#7-harmony-pro-2400) first. After a reset on 6.18 nothing
> starts its Ethernet port.

1. Unplug the Hub's micro-USB cable.
2. Press and hold the **Pair/Reset** button on the back.
3. Keep holding it and plug the cable in, into a computer you can leave connected.
4. **Keep holding until the front light flashes red fast.** Go by the light, not by a clock: the Hub
   looks at the button only after its drivers are loaded (about 10 to 20 s after power-on) and it
   must then stay pressed for 5 s more. The red flash lasts about 2 s before the Hub restarts;
   releasing later does no harm.
5. Release the button and leave the Hub powered. It restarts, erases the partition and starts the 6.18
   base system.

The running system does the reset, not U-Boot. When the light never flashes red, the kernel does not
get that far: go to [section 6](#6-recover-a-hub-whose-kernel-does-not-start).

The software reset (`factory_reset.sh`, `tools/factory_reset.py` and the web UI) is blocked on 6.18,
because it cannot put the Logitech system back.

---

## 4. After the reset

The base system runs, without Harmony-NG. Over the USB cable the Hub is **192.168.7.1** and gives your
computer 192.168.7.2.

Install your SSH public key over USB. Add the Wi-Fi network with a second command if you want it now:

```bash
python tools/set_wifi_usb.py --ssh-key ~/.ssh/harmony_owner_ed25519.pub
python tools/set_wifi_usb.py --ssid "YourNetworkName"       # asks for the password
ssh -i ~/.ssh/harmony_owner_ed25519 root@192.168.7.1 "uname -a"
```

- No key yet: `ssh-keygen -t ed25519 -f ~/.ssh/harmony_owner_ed25519`. Other key types are refused.
- The Hub made a new host key. For `ssh` itself: `ssh-keygen -R 192.168.7.1` (and the same for its
  Wi-Fi address). For the tools (`deploy_hub.py`, `backup_hub.py`, `rollback_kernel6.py`,
  `install_kernel6.py`): add `--reset-host-key`.
- A Hub without any key takes a plain `ssh` password login of `root` with the Hub's unit id as the
  password (for example, the Hub ID shown in the web UI earlier, or from `mfg.bin` in the switch
  backup). Note that `deploy_hub.py` requires key-based SSH (`BatchMode=yes`).
- On Linux, USB access needs the udev rule of [FIRST_INSTALL_HUB.md](FIRST_INSTALL_HUB.md), or `sudo`.

Do not run `tools/root_hub_usb.py` or `tools/restore_stock.py`: both are for the stock firmware.

### Option A: Install Harmony-NG again

```bash
python deploy_hub.py 192.168.7.1        # git checkout: python build/deploy_hub.py 192.168.7.1
```

The kernel and root file system are still there, so this is all (if the bundle's system images differ
from the Hub's, `deploy_hub.py` first offers to write them). Then restore the configuration file
you saved, in the web app under **Settings**, **Backup**, **Restore** (`http://<HUB_IP>:8089`).

**Bluetooth:** the reset keeps the Bluetooth chip's three stock files; a Hub reset under v4.0.0 lost
them. If Bluetooth does not start, see
[Bluetooth after a factory reset](FIRST_INSTALL_HUB.md#bluetooth-after-a-factory-reset-linux-618).

### Option B: Back to the stock firmware

This needs the folder `backups/<hub>-<date>/` that `tools/install_kernel6.py` made at the switch:

```bash
python tools/rollback_kernel6.py 192.168.7.1 backups/<hub>-<date>
```

The Hub is then as it was on that day. Do not cut the power until it is back: a cut write needs the
serial console. A Hub with U-Boot-NG (USB recovery) keeps it on the stock firmware: there a cut write
is repaired over USB instead (hold Pair while you plug the Hub in, then the installer app's repair).
That repair writes the Linux 6.18 system of the app's release, not the stock firmware: the Hub starts
as a 6.18 Hub without Harmony-NG's programs. Run the rollback again from there.

---

## 5. Serial console: opening and wiring the Hub

Only needed for sections 6 and 7 and for the stock steps of Appendix A. You need a 3.3 V USB-UART adapter and
`pyserial` (`pip install pyserial`).

### Disassembly
1. Peel back or remove the 2 rubber foot pads on the bottom of the Hub to expose 4 Phillips screws.
2. Remove all 4 screws.
3. The top and bottom plastic shells are held together by perimeter snap clips. Insert a plastic pry tool, guitar pick, or thin spudger into the seam along the rear (near the micro-USB and 3.5mm IR jacks).
4. Pry gently around the edges; the top cover will pop off cleanly.
5. Unscrew the 1 screw holding the PCB in place.
6. Lift the PCB out of the plastic casing.
7. Flip the board over.
8. Look for the J2 header

### UART Pinout
- **Standard Hub**: J2 is a 10-pin header:
  ```
    [ 2 ] [ 4 ] [ 6 ] [ 8 ] [ 10 ]
    [ 1 ] [ 3 ] [ 5 ] [ 7 ] [ 9 ]
  ```
- **Harmony Pro 2400 (`Crackerjack PB2.3`)**: J2 is a **12-pad** surface-mount test-point header on the back of the PCB (pins 1–10 match the standard Hub; pins 11–12 are extra; J3 is a separate 10-pad header).

| Pin | Label | Description | Connection to USB-UART Adapter |
|---|---|---|---|
| **2** | **RX** | Hub UART Receive (shared with CSR8811 BT TX) | Connect to adapter **TX** *(disconnect for Bluetooth)* |
| **4** | **TX** | Hub UART Transmit | Connect to adapter **RX** |
| **8** | **GND** | Ground | Connect to adapter **GND** |

![Pro 2400 J2 Pinout](images/pro2400_j2_pinout.jpg)
![Pro 2400 PCB Overview](images/pro2400_board.jpg)
*(Pro 2400 PCB photos and pinout verification courtesy of `@jes1417` in [#337](https://github.com/Harmony-NG/harmony-ng/issues/337).)*

> [!CAUTION]
> The Hub's UART uses **3.3V TTL logic**. Ensure your USB-UART adapter is set to **3.3V** (never 5V). Do not connect VCC; power the Hub normally through its micro-USB port (or PoE on Pro 2400).

> [!NOTE]
> **Pro 2400 shared UART RX (Pad 2) & Bluetooth**: Pad 2 is shared with the CSR8811 Bluetooth chip's TX. Leaving the USB-UART adapter's **TX** connected to pad 2 holds the line idle-high and blocks Bluetooth (`bccmd` / `hciattach` time out). Disconnect pad 2 after recovery so Bluetooth works.

### Serial Terminal Settings
- **Baud Rate**: `115200`
- **Data Bits**: `8`
- **Parity**: `None`
- **Stop Bits**: `1`
- **Flow Control**: `None`
- **USB-Serial Latency (Windows)**: Set the adapter's **Latency Timer** to **`1 ms`** (Device Manager -> Ports (COM & LPT) -> Properties -> Port Settings -> Advanced -> Latency Timer = `1` msec). Without 1 ms latency, `bootdelay=0` U-Boot autoboot cannot be interrupted reliably.

---

## 6. Recover a Hub whose kernel does not start

When the power went while `tools/install_kernel6.py`, `tools/rollback_kernel6.py` or an update wrote the
kernel, the image in flash is incomplete: U-Boot cannot start it and no factory reset repairs it.

> [!NOTE]
> A Hub with USB recovery (U-Boot-NG) needs none of this: after a cut kernel write it starts
> fastboot (amber) and the installer app repairs it over USB (Pro 2400: over the network).

> [!TIP]
> If the Hub is **still running** after a failed kernel write, do not restart or unplug it. Run
> the same tool again right away; no serial console is needed.

The way back is to load a recovery kernel into the Hub's RAM over the serial console. It starts SSH
and the USB network, and `tools/install_kernel6.py` then writes the flash as usual.

### What you need

- The serial console of [section 5](#5-serial-console-opening-and-wiring-the-hub).
- A micro-USB **data** cable from the Hub to the computer, for power and the USB network. Use a laptop on
  battery or another battery-backed supply. The Pro 2400 has no USB data port: see [section 7](#7-harmony-pro-2400).
- `tools/uboot_mm_load.py` and `kernel6/harmony-hub-recovery.uImage`, both in the Hub release bundle. In a git
  checkout, build the image (it becomes `build/output/kernel6/harmony-hub-recovery.uImage`):

  ```bash
  LINK=static bash build/build_busybox.sh mips
  BUSYBOX="$PWD/payload/bin/busybox" bash build/build_kernel6.sh
  ```

### Step 1: Load the recovery kernel into RAM

Leave the Hub off, close any other program that uses the serial port, and start the loader:

```bash
# Windows (replace COM6 with your port)
python tools/uboot_mm_load.py COM6 kernel6/harmony-hub-recovery.uImage --catch --boot

# Linux, macOS
python tools/uboot_mm_load.py /dev/ttyUSB0 kernel6/harmony-hub-recovery.uImage --catch --boot
```

Plug the Hub in when the tool says `Power the Hub on now`. It stops U-Boot, types the image into RAM
(about 9 minutes per MB, 20 to 25 minutes in all) and starts it. A damaged transfer is refused, not
started. If the tool never catches U-Boot, check the 1 ms latency setting of section 5.

Loading writes nothing to flash. The started kernel does use the `data` partition: on a Hub that was
still on the stock or the older 6.18 flash layout it erases the old `/cache` at once, so going back to stock
then needs the backup of the switch.

### Step 2: Check the network and your key

`uboot_mm_load.py` shows the first 60 s of the boot and exits, so the recovery banner normally appears
in its output. Open a serial terminal (115200 8N1) on the same port only if you need the shell
afterwards (press Enter to get a prompt):

```text
=== Harmony Hub 6.18.x-harmony Emergency Recovery (RAM) ===
USB network: 192.168.7.1 (connect micro-USB to PC)
Run on PC:   python tools/install_kernel6.py 192.168.7.1
```

If it also says `No SSH authorized_keys found on flash`, paste your public key into the serial shell:

```sh
echo 'ssh-ed25519 AAAA...' > /home/root/.ssh/authorized_keys && chmod 600 /home/root/.ssh/authorized_keys
```

### Step 3: Write the system again

```bash
python tools/install_kernel6.py 192.168.7.1
# SSH reports a changed host key:
python tools/install_kernel6.py 192.168.7.1 --reset-host-key
```

The tool writes the kernel, restarts the Hub from flash, waits for the root file system to be written and
installs Harmony-NG. Keep the power connected until it is done. Your configuration is kept when the
`data` partition was intact.

### The kernel starts, but you cannot log in

When the kernel in flash is good, a root shell on the serial port needs no recovery image. Stop U-Boot with
`python tools/uboot_catch.py COM6`, power the Hub on, close the tool at the `ar7240>` prompt, open a serial
terminal and type:

```text
setenv bootargs console=ttyATH0,115200 harmony.serial=1
bootm 0x9f010000
```

This is for one boot and writes nothing to flash. The system starts as usual, with Bluetooth and RF off. The
6.18 system ignores `init=/bin/sh`.

To add your SSH public key from the serial shell:

```sh
mkdir -p /home/root/.ssh && chmod 700 /home/root/.ssh
echo 'ssh-ed25519 AAAA...' > /home/root/.ssh/authorized_keys && chmod 600 /home/root/.ssh/authorized_keys
```

---

## 7. Harmony Pro 2400

The Pro 2400's micro-USB port is for power only, so the USB network (192.168.7.1), `set_wifi_usb.py`
and step 3 of section 6 do not work on it.

- **Try SSH over Ethernet first.** An emergency boot (section 2) and the 6.18 base system (before
  `deploy_hub.py`, or after a hardware factory reset) ask for an address on Ethernet as well as Wi-Fi.
  Kernels built before the fix for [#758](https://github.com/Harmony-NG/harmony-ng/issues/758) asked on Wi-Fi only,
  so an Ethernet-only Pro was on no network then; update `install_kernel6.py`'s bundle first.
- **If the Hub is still on no network** (an older kernel, or no SSH key left after a reset), connect the serial
  console (section 5), start the Hub with `harmony.serial=1` (end of section 6), and bring the Ethernet port up
  in the serial shell:

  ```sh
  ifconfig eth1 up
  udhcpc -i eth1
  mkdir -p /home/root/.ssh && chmod 700 /home/root/.ssh
  echo 'ssh-ed25519 AAAA...' > /home/root/.ssh/authorized_keys && chmod 600 /home/root/.ssh/authorized_keys
  ```

  Then run `deploy_hub.py` against the address `udhcpc` prints (`deploy_hub.py` requires key-based
  SSH and does not prompt for a password).
- **The kernel does not start**: the recovery image only has the USB network, so it gives a Pro 2400 a serial
  shell but no way to run `install_kernel6.py`. When only the kernel partition is damaged (a kernel write that
  was cut off) and the rest of the system is intact, load the normal kernel into RAM instead: see
  [Pro 2400: Recover a kernel that does not start](#pro-2400-recover-a-kernel-that-does-not-start) below.

> [!NOTE]
> The serial steps above were confirmed on a Pro 2400 (10.0.152, Ethernet only) in #758.

### Pro 2400: Recover a kernel that does not start

**When to use this.** The Pro never comes back on your network, typically after the power went while a tool or
an update was writing the kernel (the first part of the system the Hub loads). A factory reset does not repair it.

Section 6's recovery kernel only talks over USB, which the Pro does not have. Instead, you load the **normal**
kernel into the Pro's memory (RAM). The Pro then starts as usual and reconnects to your network over Ethernet,
so a tool can write the kernel to flash again.

**What you need**

- The serial console of [section 5](#5-serial-console-opening-and-wiring-the-hub) (the case has to be opened).
- The Pro on your network by Ethernet, and a computer on the same network.
- `kernel6/harmony-hub-flash.uImage` from the Hub release bundle (**not** `harmony-hub-recovery.uImage`), from
  the bundle of the **same Harmony-NG version** the Pro was running. The Ethernet driver is a module on the Pro's
  root file system, and it only loads with the kernel it was built with: with a kernel from another version, the
  Pro starts but never comes back on Ethernet. If you don't know the version, try the latest bundle first, then
  the one before.

#### Step 1: Load the kernel into RAM

There are two ways to do this. Option A, over the serial console, is automatic and should be your first choice.
Option B, over Ethernet with TFTP, needs more setup: use it if option A keeps failing, for example over an
unreliable serial connection.

**Option A: Over the serial console**

This uses the same tool as step 1 of section 6.

1. **Leave the Pro unplugged** and start the tool:

   ```bash
   # Windows (replace COM6 with your port)
   python tools/uboot_mm_load.py COM6 kernel6/harmony-hub-flash.uImage --catch --boot

   # Linux, macOS
   python tools/uboot_mm_load.py /dev/ttyUSB0 kernel6/harmony-hub-flash.uImage --catch --boot
   ```

2. **Plug the Pro in** when the tool says `Power the Hub on now`. Typing the kernel in takes **about 15 minutes**
   (about 9 minutes per MB): the tool is not stuck, do not unplug anything while it runs. If it never catches
   U-Boot (the boot loader), check the 1 ms latency setting of section 5.

**Option B: Over Ethernet with TFTP**

The Pro's boot loader can download the image from your computer with TFTP, a simple file transfer protocol.

1. **Set up a TFTP server** on your computer. Any TFTP server works: most Linux distributions package one, and
   free ones exist for Windows and macOS. Put `harmony-hub-flash.uImage` in the server's folder, and allow
   incoming UDP port 69 through your computer's firewall.
2. **Stop the boot loader:** run `python tools/uboot_catch.py <port>` (`COM6` on Windows, `/dev/ttyUSB0` on
   Linux, for example), plug the Pro in, close the tool at the `ar7240>` prompt, and open a serial terminal
   (115200 8N1) on the same port.
3. **Choose an address for the Pro.** The boot loader cannot get one from your router (it has no DHCP), so
   pick an unused address in your computer's range: for example `192.168.1.250` when the computer is
   `192.168.1.20`. Then type these commands, with both addresses filled in:

   ```text
   setenv ipaddr <a free address on your network>
   setenv serverip <your computer's address>
   setenv ethact eth1
   tftpboot 0x81000000 harmony-hub-flash.uImage
   bootm 0x81000000
   ```

   - `eth0 link down` and `FAIL` are normal: it then uses `eth1`, the Ethernet port.
   - A good download ends with `Bytes transferred = ...`; `T T T` (timeouts) means check the addresses, the
     cable and the firewall.
4. **Afterwards**, stop the TFTP server and remove the firewall exception.

#### Step 2: Wait for the Pro to start

The boot loader first checks the image (`Verifying Checksum ... OK`) and
refuses a damaged one. The Pro is back on your network after a minute or two. The front light stays steady and
shows no progress, so look for the Pro in your router's device list. If it does not come back:

1. **Check the bundle first.** A kernel from another Harmony-NG version than the Pro's starts but cannot load
   the Ethernet driver. Try again with the kernel of the matching bundle (see "What you need").
2. If the matching kernel doesn't bring it back either, more than the kernel is damaged: ask on
   [Discord](https://discord.gg/jRBYkZa4sG) or in an issue before you try anything else.

#### Step 3: Write the kernel back to flash

Keep the power connected until the tool is done:

```bash
python tools/install_kernel6.py <HUB_IP>
```

The tool writes the kernel and restarts the Pro from flash on its own (it prints `back:` with the version once
the Pro is up), then runs the deploy (`build/deploy_hub.py`). When the deploy is done, the Pro is on your network
and its web UI comes back. Your configuration is kept when the `data` partition was intact.

> [!NOTE]
> Starting `harmony-hub-flash.uImage` from RAM was confirmed on a working Pro 2400 (10.0.152) over TFTP and over
> serial with `uboot_mm_load.py` (#759); the Pro came up on Ethernet with Harmony-NG running. Rewriting an actually
> damaged kernel partition has not been tried on a Pro yet.

---

## 8. Screen remotes

A remote whose `remote_ui` does not start: [REMOTE.md](REMOTE.md#recovery-when-remote_ui-does-not-start-or-keeps-restarting).
The hardware factory reset (`Menu` + `Off`) and the way back from Linux 6.18 are in
[FIRST_INSTALL_REMOTE.md](FIRST_INSTALL_REMOTE.md), sections 7 and 8. Unlike the Hub, a remote keeps its
stock system: on 6.18 the reset first puts the stock kernel back, then resets to the Logitech firmware.

---

## Appendix A: Hubs on the stock kernel (2.6.31)

For Hubs that were never switched to Linux 6.18, or were rolled back. None of this works on 6.18.

On these Hubs the Logitech system is in a read-only partition, and every change lives in a writable layer
over it (`/mnt/data` and `/cache`). A reset empties that layer, so it repairs everything except a broken kernel
or boot loader.

### A.1 Factory reset

The button steps are those of [section 3](#3-hardware-factory-reset): hold Pair/Reset while plugging the cable in,
15 to 20 s, until the light flashes red fast. The Hub restarts into the Logitech firmware within a minute; the light then
pulses red slowly. Afterwards, either:

- **Install Harmony-NG 4**, on a battery-backed supply:

  ```bash
  python tools/root_hub_usb.py --wifi-ssid "YourNetwork" --no-backup   # asks for the Wi-Fi password
  python tools/install_kernel6.py <HUB_IP>
  ```

  `--no-backup` keeps your earlier `backups/stock_hub_backup_latest.tar` from being replaced by one of the
  empty Hub.
- **Restore your Logitech configuration** from the backup the root tool made:

  ```bash
  python tools/restore_stock.py --backup backups/stock_hub_backup_latest.tar
  ```

  Options and requirements: [FIRST_INSTALL_HUB.md](FIRST_INSTALL_HUB.md#restore-stock-with-full-configuration).

The reset Hub refuses the local connection on port 8088 (`401 Wrong hubId`) until it has an account. The USB root
tool does not need that connection, so no cloud is involved. A Pro 2400 is rooted over the network instead
(`tools/root_hub_lan.py`).

### A.2 SSH over the serial console

Only when the reset and the USB root tool both fail. You need section 5, a git checkout
(`tools/unbrick_recovery/` is not in the bundles) and a Hub that still has its Wi-Fi settings in
`/etc/wpa_supplicant.conf`.

**1. Start a root shell.** Stop U-Boot with `python tools/uboot_catch.py COM4`, then in a serial terminal:

```text
setenv bootargs console=ttyS0,115200 init=/bin/sh
bootm 0x9f010000
```

**2. Mount the file systems:**

```sh
# Mount volatile ramfs and link /tmp
mkdir -p /var/volatile/tmp /var/volatile/run /var/volatile/log
ln -sf /var/volatile/tmp /tmp

# Mount all storage partitions and remount unionfs as read-write
mount -a
mount -o remount,rw /

# Verify write access
mkdir -p /usr/sbin
touch /usr/sbin/test && rm -f /usr/sbin/test
```

**3. Start the Wi-Fi**, with the modules in this order:

```sh
D=/lib/modules/$(uname -r)
insmod $D/asf.ko
insmod $D/adf.ko
insmod $D/ath_hal.ko
insmod $D/ath_rate_atheros.ko
insmod $D/ath_dev.ko
insmod $D/umac.ko

# Create the station interface and connect using existing credentials
wlanconfig ath0 create wlandev wifi0 wlanmode sta
wpa_supplicant -B -iath0 -c /etc/wpa_supplicant.conf
udhcpc -i ath0
```

**4. Copy the SSH server to the Hub.** On the computer, on the same network:

```bash
python tools/unbrick_recovery/serve_dropbear.py --hub <HUB_IP>
```

It prints the computer's address and the file's MD5, and waits on port 9999. Add `--bind <PC_IP>` when it
shows an address the Hub cannot reach. In the Hub's serial shell, paste the contents of
[`upload_recv.sh`](../tools/unbrick_recovery/upload_recv.sh), which makes `/tmp/recv` (4332 bytes), then:

```sh
/tmp/recv <YOUR_PC_IP> 9999 > /tmp/dropbearmulti
md5sum /tmp/dropbearmulti        # must be the MD5 the computer printed
mv /tmp/dropbearmulti /usr/sbin/dropbearmulti
```

**5. Install it permanently:**

```sh
# 1. Make executable; /usr/sbin/dropbear is a small wrapper that allows key logins only
#    (-s: no password logins, -g: none for root either)
chmod 755 /usr/sbin/dropbearmulti
printf '#!/bin/sh\nexec /usr/sbin/dropbearmulti dropbear -s -g "$@"\n' > /usr/sbin/dropbear
chmod 755 /usr/sbin/dropbear
ln -sf /usr/sbin/dropbearmulti /usr/sbin/dropbearkey

# 2. Generate the Ed25519 host key (the only host key type this dropbearmulti loads)
mkdir -p /etc/dropbear /root/.ssh
/usr/sbin/dropbearkey -t ed25519 -f /etc/dropbear/dropbear_ed25519_host_key

# 3. Create the boot trigger file
# Stock /etc/init.d/rcS checks: if [ -r /etc/tdeenable -a -x /usr/sbin/dropbear ]; then dropbear; fi
touch /etc/tdeenable

# 4. Install your SSH public key
# Dropbearmulti takes ED25519 keys only (ssh-keygen -t ed25519). The server reads
# <root home>/.ssh/authorized_keys, and root's home in the Hub's /etc/passwd is /home/root:
ROOT_HOME=$(awk -F: '$1=="root"{print $6}' /etc/passwd); ROOT_HOME=${ROOT_HOME:-/home/root}
mkdir -p "$ROOT_HOME/.ssh" && chmod 700 "$ROOT_HOME/.ssh"
echo "<YOUR_SSH_PUBLIC_KEY>" > "$ROOT_HOME/.ssh/authorized_keys"
chmod 600 "$ROOT_HOME/.ssh/authorized_keys"
# the same key where older tools look for it
cp "$ROOT_HOME/.ssh/authorized_keys" /etc/dropbear/authorized_keys
cp "$ROOT_HOME/.ssh/authorized_keys" /root/.ssh/authorized_keys

# 5. (Optional) Set blank root password for direct console access (SSH still takes keys only)
sed -i 's/^root:[^:]*:/root::/' /etc/passwd

```

**6. Restart** with `reboot -f` and log in: `ssh -i ~/.ssh/harmony_owner_ed25519 root@<HUB_IP>`. From here,
`tools/install_kernel6.py` can switch the Hub to Harmony-NG 4.
