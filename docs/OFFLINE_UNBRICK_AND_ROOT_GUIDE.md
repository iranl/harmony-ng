# Harmony Hub: Complete Offline Unbrick, Recovery & Cloud-Free Root Guide

This guide documents the complete hardware and software procedure for recovering a bricked, boot-looping, or factory-reset Logitech Harmony Hub and restoring persistent root SSH access **without requiring the Logitech Cloud, the MyHarmony desktop app, or the Harmony mobile app**.

---

> [!IMPORTANT]
> ### ⚠️ Factory Reset is ALWAYS Preferred Above Serial Console Recovery
> **Do NOT open the Hub casing or solder UART wires unless a hardware factory reset fails!**
> 
> - **Zero Risk & No Disassembly**: The Hub's read-only factory filesystem (`mtd3`, SquashFS) is physically immutable. Custom software, boot scripts (`rcS.local`), and configuration files only live on the writable UnionFS overlay (`mtd4` /mnt/data and `mtd5` /cache).
> - **Instant Recovery**: Performing a **Hardware Factory Reset** (holding the Pair/Reset button while plugging USB into your PC) completely wipes corrupted writable partitions back to pristine factory state in 30 seconds.
> - **Automated Re-Root & Full Configuration Restore**: After factory resetting, you can immediately restore your Hub with full configuration intact using `python tools/restore_stock.py`, or re-root offline over USB HID in 60 seconds using `python tools/root_hub_usb.py`.
> - **Serial Console UART Recovery** (Sections 2–9 below) is an emergency last-resort procedure intended for **failed/interrupted kernel installations** (power cut while writing `kernel`/`kernel2` to flash, which a hardware factory reset cannot fix), rare bootloader (U-Boot) issues, or hardware diagnostic debugging.

---

## 0. Overview & Architecture

### The Hardware
- **SoC**: Atheros AR9330 "Hornet" (MIPS 24Kc big-endian, 400 MHz; 64 MB RAM, 16 MB SPI NOR).
- **RAM**: 64 MB DDR.
- **Flash**: 16 MB SPI Flash.
  - `mtd0`: U-Boot bootloader (`ar7240`).
  - `mtd1`: Kernel image 1 (`0x9f010000`).
  - `mtd2`: Kernel image 2 (`0x9f100000`).
  - `mtd3`: Root filesystem (SquashFS, read-only factory image).
  - `mtd4`: User data partition (`/mnt/data`, JFFS2, read-write overlay).
  - `mtd5`: Cache partition (`/cache`, JFFS2).

### The UnionFS Layer
The Hub boots with a UnionFS overlay where `/` is composed of:
```text
none on / type unionfs (rw,dirs=/mnt/data=rw:/mnt/root=ro)
```
- Any file modified in `/etc`, `/usr`, or `/data` is stored on `/mnt/data`.
- If an init script (such as `/etc/init.d/rcS` or `/etc/init.d/rcS.local`) is corrupted or causes a panic loop, the original untouched factory copy still exists in the read-only SquashFS `/mnt/root/etc/init.d/rcS`.
- The factory reset function simply formats and wipes `/mnt/data` and `/cache`, instantly reverting all modifications to stock.

### Why the Stock Firmware Blocks Root Without Cloud
When a hub is factory reset, `/data/resources/Context.json` is erased. In this state, Logitech's stock daemon (`luaworks`) on port 8088 rejects all local WebSocket connections with `401 Wrong hubId` because no account or device profile has been loaded yet. 
**Our USB HID root tools bypass the entire cloud provisioning step** and directly install persistent SSH into the system overlay over USB without needing serial console access.

---

## 1. Hardware Factory Reset via Pair Button (Preferred Method)

To revert any changes, fix a boot-loop, or recover an unresponsive Hub without opening the case:

> [!TIP]
> **Try SSH first.** A Hub with Harmony-NG counts its boots. When 5 boots in a row did not stay up for 5 minutes, the next boot is an emergency boot: the boot script starts only Wi-Fi and Dropbear SSH, none of the Harmony-NG services, and writes `/tmp/emergency_recovery.log`. The Hub then still answers `ssh`, so you can look at it or deploy again (`deploy_hub.py`) without a reset. The two boots after an emergency boot are normal tries again.

### Step 1.1: Initiate Factory Reset
1. **Unplug the micro-USB cable** from the rear of the Harmony Hub (Hub powered OFF).
2. Locate the circular **Pair/Reset** button on the back panel (next to the micro-USB port and 3.5mm IR blaster jacks).
3. **Press and hold down the Pair/Reset button**.
4. While keeping the button pressed down firmly, **plug the micro-USB cable into a USB port on your PC** (or USB power adapter).
5. **Continue holding the Pair/Reset button for 15 to 20 seconds**.
6. Observe the front status LED:
   - The LED will initially turn off or flash briefly.
   - Once the front LED begins **flashing red rapidly**, release the Pair/Reset button.
7. The Hub will execute U-Boot factory recovery:
   - Formats and clears the JFFS2 writable overlay partitions (`/data` and `/cache`).
   - Removes all custom daemons (`hub_daemon`, `hub_rf`), startup scripts, and Dropbear keys.
   - Preserves the untouched, read-only factory SquashFS filesystem.
   - Automatically reboots into clean Logitech factory firmware (~30–45 seconds).
8. Factory reset is complete when the front LED transitions to a **slow, steady red pulse** (indicating unconfigured factory state, waiting for setup).

### Step 1.2: Post-Reset Recovery Options

After the factory reset completes, choose one of two paths:

#### Option A: Return to Stock with Full Configuration Restored (All-In-One Script)
If you previously backed up your Hub or gained root using `tools/root_hub_usb.py` (which creates an automatic stock backup of `/cache` and `/data` in plain `.tar` format), restore your original configuration, Wi-Fi credentials, activities, and devices in a single command:

```bash
# All-in-one restore (gains root over USB, stops daemons, restores /cache and /data, syncs, reboots)
python tools/restore_stock.py

# Or specify a custom backup file:
python tools/restore_stock.py --backup backups/stock_hub_backup_latest.tar

# Optional: remove SSH access again (Dropbear, /etc/tdeenable, /etc/nowatchdog); the emptied root password stays:
python tools/restore_stock.py --pure-stock
```

The script automatically:
1. Connects to the Hub over USB HID (`046D:C129` only: on a Pro 2400, which has no USB data port, pass `--skip-usb-root --hub-ip <ip>` while SSH works; after a reset root it over LAN first with `python tools/root_hub_lan.py <ip> --no-backup`).
2. Configures Wi-Fi credentials over USB if needed.
3. Stages the Dropbear payload to `/sys/dropbear` and boots into root SSH.
4. Kills the stock and Harmony-NG daemons (a fixed list; Dropbear keeps running) to release flash file locks.
5. Transfers and extracts your backed-up `/cache` and `/data` partitions (plain uncompressed tar, no gzip on Hub).
6. Safely flushes eraseblock buffers (`sync; sync; sleep 2; verify /bin/sh -c 'true'`).
7. Reboots the Hub into fully configured stock Logitech firmware.

Before it starts:
- The script asks you to type `RESTORE` before it changes anything (`--force` skips the question).
- A factory-reset Hub has no BusyBox with `tar`, so the script copies one from the PC: `tools/bin/busybox` of the release bundle. In a git checkout build it first with `TOOLCHAIN_VER=2017.05 LINK=static ./build/build_busybox.sh mips` (it writes `payload/bin/busybox_stock`: the stock kernel needs the 2017.05 build); without it the restore stops.
- The PC must reach the Hub's Wi-Fi address (port 8088 or 22), so both must be on the same network.
- Without `--backup` the script takes `backups/stock_hub_backup_latest.tar`. Every run of `tools/root_hub_usb.py` replaces that file, so if you rooted the Hub again after the reset, name the dated backup with `--backup`.

#### Option B: Re-Root and Deploy Harmony-NG
If you wish to reinstall Harmony-NG after a clean reset:

> [!CAUTION]
> **Battery-Backed Power Required**: Only run `tools/install_kernel6.py` when the Hub is powered from a **battery-backed device** (e.g., a power bank or laptop). Losing power during kernel installation risks soft-bricking the Hub and requiring serial recovery (Section 9).

```bash
# 1. Provision Wi-Fi and gain root over USB (with automatic stock backup):
python tools/root_hub_usb.py --wifi-ssid "YourNetwork"   # asks for the Wi-Fi password

# 2. Switch to the Linux 6.18 system and deploy Harmony-NG (the tool runs the deployment itself;
#    deploy_hub.py alone refuses a Hub on the stock kernel):
python tools/install_kernel6.py <HUB_IP>
```

The backup that step 1 takes is of the reset Hub, and it replaces `backups/stock_hub_backup_latest.tar`. The dated `stock_hub_backup_<timestamp>.tar` files of earlier runs stay; pass `--no-backup` in step 1 to keep the latest one as it is.

---

## 2. Hardware Preparation & UART Pinout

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
*(Pro 2400 PCB photos and pinout verification courtesy of `@jes1417` in [#337](https://github.com/iranl/harmony-ng/issues/337).)*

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

## 3. Entering Single-User Mode (U-Boot Interruption)

Stock U-Boot prints `Hit any key to stop autoboot: 0` (`bootdelay=0` on Pro 2400) and gives only a tiny window before booting the kernel. A single Enter keystroke usually misses it—use a **continuous key flood** (with 1 ms USB-serial latency set above):

1. Run the included U-Boot catcher before powering the Hub (requires `pyserial`):
   ```bash
   python tools/uboot_catch.py COM4
   ```
   *(Or in PuTTY / Tera Term / `picocom -b 115200 /dev/ttyUSB0`, hold/spam **Enter** before applying power.)*
2. Plug in the micro-USB power cable (or PoE Ethernet on Pro 2400).
3. U-Boot halts autoboot and drops to:
   ```text
   ar7240> 
   ```
4. Close `uboot_catch.py` and open your serial terminal on the same port, then press Enter.

5. In U-Boot, boot into a single-user root shell with active serial console:
   ```text
   setenv bootargs console=ttyS0,115200 init=/bin/sh
   bootm 0x9f010000
   ```
   *(Note: This does not modify the flash environment; it only applies to the current boot).*

6. Linux will boot directly to a root prompt:
   ```text
   /# 
   ```

   **Linux 6.18 system:** its kernel ignores `init=` (its init always runs the boot script, and
   Bluetooth then takes the serial port). Ask the boot script to keep the serial console for this
   boot instead; the system starts as usual, with a root shell on the serial port and Bluetooth + RF (`harmony_cc2544`) off:
   ```text
   setenv bootargs console=ttyATH0,115200 harmony.serial=1
   bootm 0x9f010000
   ```

---

## 4. Initializing Filesystems in Single-User Mode

Because `/bin/sh` bypassed `/sbin/init`, standard filesystems must be mounted manually:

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

---

## 5. Bringing Up Wi-Fi in Single-User Mode

The Wi-Fi kernel modules must be inserted in their exact dependency order:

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

Wait 3–5 seconds. You will see:
```text
Sending select for <Hub_IP>...
Lease of <Hub_IP> obtained, lease time ...
```

---

## 6. Transferring Dropbear SSH Without Cloud

The factory SquashFS on Harmony Hub does not include `dropbear`. We use a tiny 4 KB TCP receiver helper that can be pasted over serial, which then pulls the full 577 KB `dropbearmulti` binary over Wi-Fi in 1 second.

All required tools are stored in [`tools/unbrick_recovery/`](../tools/unbrick_recovery) of the git repository. The release bundles do not contain them, so sections 6 to 8 need a git checkout:

### Step A: Start the TCP Server on your PC
On your computer (connected to the same Wi-Fi/LAN), run:
```bash
python tools/unbrick_recovery/serve_dropbear.py --hub <HUB_IP>
```
This prints your PC's IP, the MD5 of the file it serves, and begins listening on port `9999`. With `--hub` only the Hub's address gets the file (another host that connects first is turned away); add `--bind <PC_IP>` when the printed address is not the one the Hub can reach (VPN, several networks).

### Step B: Create `/tmp/recv` on the Hub
In your serial terminal on the Hub, paste the contents of [`tools/unbrick_recovery/upload_recv.sh`](../tools/unbrick_recovery/upload_recv.sh):
*(This script has 70 lines: 68 of them `echo -ne "\x..." >> /tmp/recv`, and it finishes with `chmod +x /tmp/recv`).*

Verify on the Hub:
```sh
ls -l /tmp/recv
# Output should show: 4332 bytes
```

### Step C: Pull `dropbearmulti` over Wi-Fi
On the Hub, run:
```sh
/tmp/recv <YOUR_PC_IP> 9999 > /tmp/dropbearmulti
```
Verify the downloaded binary against the MD5 the server printed, and move it into place only if it matches (a transfer cut short leaves a shorter file):
```sh
md5sum /tmp/dropbearmulti
mv /tmp/dropbearmulti /usr/sbin/dropbearmulti
```

---

## 7. Installing Dropbear Permanently

Now configure the system so Dropbear starts on every normal boot:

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

---

## 8. Rebooting into Production Multi-User Mode

Reboot the Hub cleanly:
```sh
reboot -f
```

The Hub will now boot normally into `/sbin/init`:

Verify from your PC:
```bash
ssh -i ~/.ssh/harmony_owner_ed25519 root@<Hub_IP> "uname -a; id"
```

You now have permanent root SSH access again when recovering from a bricked state.

---

## 9. Recovering from a Failed Linux 6.18 Kernel Install

If power was disconnected while `tools/install_kernel6.py` (or an OTA update) was writing `kernel`/`kernel2`, the kernel partition in SPI NOR flash may be incomplete. In that state U-Boot cannot boot from flash, and a **hardware factory reset will not fix it** (factory reset only wipes `data` and `cache`).

You can recover without desoldering the flash chip by loading the emergency recovery kernel (`harmony-hub-recovery.uImage`) into RAM over the serial console with `tools/uboot_mm_load.py`. Its minimal RAM filesystem mounts your flash `data` partition, starts Dropbear SSH, and brings up USB Gadget networking (`192.168.7.1`) so `tools/install_kernel6.py` can run normally to re-flash the Hub.

### Prerequisites
- Serial UART adapter wired to J2 (Section 2).
- `pyserial` installed on your PC (`pip install pyserial`).
- **Battery-backed power** and a **micro-USB data cable** connecting the Hub to your PC (for example, a laptop USB port powering both the Hub and USB Gadget network, or a powered USB hub on a battery-backed UPS).
- `tools/uboot_mm_load.py` and `kernel6/harmony-hub-recovery.uImage` (included in tagged release bundles; in a git checkout, built with `LINK=static bash build/build_busybox.sh mips && BUSYBOX="$PWD/payload/bin/busybox" bash build/build_kernel6.sh` into `build/output/kernel6/harmony-hub-recovery.uImage`).

### Step 1: Load and Boot the Recovery Kernel into RAM
Close any other serial terminal program holding the COM/tty port, then start `uboot_mm_load.py` **before** powering on the Hub:

```bash
# Windows example (replace COM6 with your USB-UART port):
python tools/uboot_mm_load.py COM6 kernel6/harmony-hub-recovery.uImage --catch --boot

# Linux/macOS example:
python tools/uboot_mm_load.py /dev/ttyUSB0 kernel6/harmony-hub-recovery.uImage --catch --boot
```

Plug in the Hub when prompted (`Power the Hub on now...`). `uboot_mm_load.py` stops U-Boot autoboot, transfers the image word-by-word at 115200 baud (~9 minutes per MB; ~20–25 minutes total), and runs `bootm 0x81000000`. Nothing is written to flash while the image loads into RAM; once booted, the recovery kernel mounts `data` (on a stock or old-layout Hub, this erases `/cache` at once just like the first 6.18 boot, so returning to stock requires your switch backup).

### Step 2: Verify USB Network and SSH Key
Once `uboot_mm_load.py` finishes (it exits after `--watch`), open a serial terminal (115200 8N1) on the same port. Once the recovery kernel finishes booting, it prints:
```text
=== Harmony Hub 6.18.65-harmony Emergency Recovery (RAM) ===
USB network: 192.168.7.1 (connect micro-USB to PC)
Run on PC:   python tools/install_kernel6.py 192.168.7.1
```

Your PC should receive `192.168.7.2` over the Hub's USB CDC NCM network adapter.
- If the recovery console warns `No SSH authorized_keys found on flash`, paste your Ed25519 public key (from `~/.ssh/harmony_owner_ed25519.pub`) directly into the serial shell:
  ```sh
  echo 'ssh-ed25519 AAAA...' > /home/root/.ssh/authorized_keys && chmod 600 /home/root/.ssh/authorized_keys
  ```

### Step 3: Re-Run `install_kernel6.py`
From your PC, run `install_kernel6.py` against the recovery IP `192.168.7.1`:

```bash
python tools/install_kernel6.py 192.168.7.1
```

If SSH reports a changed host key (for example, if the Hub previously only had an RSA host key), re-run with `--reset-host-key`:
```bash
python tools/install_kernel6.py 192.168.7.1 --reset-host-key
```

`install_kernel6.py` will stage `harmony-hub-rootfs.sqfs`, write `harmony-hub-flash.uImage` to `kernel`/`kernel2`, reboot into the flash-installed 6.18 system, and deploy Harmony-NG. Keep the Hub connected to battery-backed power until the entire process completes.