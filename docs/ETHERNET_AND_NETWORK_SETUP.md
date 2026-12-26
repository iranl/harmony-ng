# Harmony Hub - USB Ethernet & Network Configuration Guide

This guide covers setting up and configuring **high-speed USB Ethernet networking** on the **Logitech Harmony Hub** using **Harmony-NG**.

---

## 1. Overview & Architecture

Stock Logitech firmware permanently restricts the Harmony Hub to 2.4 GHz Wi-Fi (`ath0`). The internal Micro-USB port was only configured for USB Device Gadget mode.

**Harmony-NG** introduces a dynamic USB host subsystem and network watchdog:
- **Standard Harmony Hub (USB Host Mode)**:
  - Dynamically switches the USB controller to host mode (`start_usb_eth.sh` unloads the gadget drivers and loads `ehci-hcd`). On legacy Linux 2.6.31, it registers the dormant `ar7240-ehci.0` platform device via `register_ehci`; on Linux 6.18, USB host mode and high-speed EHCI are natively probed via upstream Device Tree.
  - Requires an **OTG Micro-USB Ethernet Adapter with Power Cable** to provide both 5V DC power and a 10/100 Mbps RJ45 port.
- **Harmony Hub Pro 2400 (Native Onboard RJ45 & PoE)**:
  - Features a dedicated onboard Atheros GMAC + AR9331 switch (**`eth1`** bridge over `eth0` + `lan0`–`lan3` on Linux 6.18) wired to a physical RJ45 port with 802.3af Power-over-Ethernet (PoE) hardware.
  - **Power-Only Micro-USB**: On the Pro 2400, the Micro-USB port provides power only (no USB data/gadget enumeration). Onboard Ethernet (`eth1`) cannot be disabled, and a fallback Wi-Fi network is required during `deploy_hub.py`.
  - `network_manager.sh` detects onboard `eth1` automatically, manages routing and DNS transitions, and keeps the stock Logitech HAL notified via `/tmp/eth_conn_pipe`.
- **Automatic Hotplug & Dynamic Failover**: The built-in network monitor (`network_manager.sh`) checks Ethernet PHY carrier state every 3 seconds:
  - **Ethernet Connected (Link Up)**: All traffic immediately migrates to Ethernet (`eth1` on Pro 2400; on a standard Hub the USB adapter's interface, usually `eth2`: `network_manager.sh` never takes `eth0` or `eth1` as a USB adapter). Subnet routes and default gateway are switched to the wired interface. In DHCP mode this happens once Ethernet has a lease of its own (often another address than on Wi-Fi); until then the Hub stays on Wi-Fi.
  - **Ethernet Disconnected (Cable Unplugged / Switch Off)**: Traffic automatically falls back to 2.4 GHz Wi-Fi (`ath0`) without dropping daemon services or activities: within 3 to 6 seconds with a static address (the monitor acts on two checks in a row without link; a single one, such as a link drop of about a second, changes nothing), and after a new DHCP lease in DHCP mode (the monitor waits up to 10 more seconds for it).
  - **No Wi-Fi to fall back to**: when the link is lost while the Hub runs with `ETH_FALLBACK_WIFI=0`, or with no Wi-Fi network stored (a Pro 2400 set up for Ethernet only), the address and the DHCP client stay on Ethernet. The Hub is offline until the link is back, and reachable again as soon as it is while its DHCP lease lasts (after a longer outage, once the DHCP client gets a new lease). A Hub that starts without an Ethernet link still uses Wi-Fi.
- **Unified Static IP Handover**: When configured with a static IP, the Hub maintains the **exact same IP address** across both Ethernet and Wi-Fi. Upon link handover, gratuitous ARP frames (`arping -U -A`) notify your home router and switches instantly, keeping all open Home Assistant, MQTT, WebSocket, and REST connections alive with zero reconnection delay.
- **MIPS Big-Endian Offload Correction (`eth_fix`)**: On legacy Linux 2.6.31, the Hub's MIPS 24Kc big-endian architecture causes hardware TX checksum corruption in vendor USB Ethernet drivers (such as Realtek `r8152.ko`). Harmony-NG includes a dedicated userspace helper (`eth_fix`) that automatically disables buggy hardware offloads via `SIOCETHTOOL` ioctl so that the Linux kernel computes 100% compliant TCP/UDP checksums in software. (On Linux 6.18, upstream drivers manage offloads natively without requiring `eth_fix`).

---

## 2. Tested & Recommended Hardware

Because the Hub requires power through its Micro-USB connector, you need an **OTG Micro-USB Ethernet Adapter with Power Cable** (commonly sold for streaming sticks like Chromecast, Fire TV Stick, and Google Home Mini).

### Verified Working Adapter
- **Tested Model**: [**Micro-USB to RJ45 Ethernet Adapter with USB Power Supply**](https://www.amazon.de/dp/B0G25K13VY) (Amazon.de)
- **Chipset**: Realtek RTL8152B (USB 2.0 10/100 Mbps Fast Ethernet)
- **USB ID**: `0BDA:8152`
- **Driver**: `r8152.ko` (checksum offload fix handled via `hub_util eth_fix`)
- **Features**: Dedicated USB-A male cable for 5V power input, Micro-USB male plug for Hub, RJ45 100Base-TX Ethernet jack with link and activity LEDs.

```
       +----------------------------+
       |   5V USB Power Supply      |
       +--------------+-------------+
                      | USB-A (Power In)
                      v
+---------------------+---------------------+
| Micro-USB OTG Ethernet Adapter            |
| (Realtek RTL8152 / ASIX / SMSC)           |
+----------+--------------------------+-----+
           | RJ45 Ethernet Cable      | Micro-USB Male (Data + Power)
           v                          v
   +---------------+          +---------------+
   | Router/Switch |          |  Harmony Hub  |
   +---------------+          +---------------+
```

### Supported USB Ethernet Chipsets
The Linux 6.18 Hub system carries these drivers in its root file system (`build/kernel6/modules.list`): nothing is downloaded (an adapter can be the Hub's only network; USB sticks and USB Wi-Fi adapters are downloaded packages, [KERNEL_PACKAGES.md](KERNEL_PACKAGES.md)). With the Hub's USB port in host mode, `start_usb_eth.sh` reads the adapter's USB ID and loads its driver (`modprobe`, with the modules it needs). The kernel's drivers bind every ID of their family, so the list below is wider than the old stock-kernel builds.

> [!WARNING]
> **Use a high-speed (USB 2.0, 480 Mbps) adapter, hub or OTG cable.** On the stock kernel a network adapter at full or low speed (USB 1.1, or behind a USB 1.1 hub as in some OTG cables) froze the Hub as soon as its driver waited for received data. Until this is tested on Linux 6.18, `start_usb_eth.sh` loads no network driver while such a device is on the bus and logs `runs at full or low speed (USB 1.1)`. Check the speed with `cat /sys/bus/usb/devices/*/speed` (`480` is high speed, `12` full speed).

| Chipset Family | Example USB IDs | Driver | Notes |
| :--- | :--- | :--- | :--- |
| **Realtek RTL8152 / RTL8153** | `0BDA:8152`, `0BDA:8153`, `2357:0601` | `r8152` | Tested on the stock kernel (`0BDA:8152`, `0BDA:8153`). Not yet tested on Linux 6.18. |
| **ASIX AX88772 / AX88772B / AX88178** | `0B95:7720`, `0B95:772A`, `0B95:772B`, `0B95:1780`, `077B:2226`, `0846:1040` | `asix` | Not yet tested on Linux 6.18. |
| **ASIX AX88179 / AX88178A** | `0B95:1790`, `0B95:178A` | `ax88179_178a` | Gigabit (the Hub's USB 2.0 port limits it). Not tested on a Hub. |
| **SMSC / Microchip LAN95xx** | `0424:9500`, `0424:EC00`, `0424:9505` | `smsc95xx` | Not tested on a Hub. |
| **Davicom DM96xx** | `0A46:9601`, `0A46:9620` | `dm9601` | Not tested on a Hub. |
| **USB CDC-Ethernet / CDC-NCM** | Class `02` Subclass `06` / `0D` | `cdc_ether`, `cdc_ncm` | Phones, docks and generic adapters. Not tested on a Hub. |
| **Realtek RTL8150** | `0BDA:8150` | `rtl8150` | A USB 1.1 (full speed) device: no driver is loaded for it while the guard above is in place. |

---

## 3. Configuration & Web Console

### Viewing Network Status
Open the web app at `http://<YOUR_HUB_IP>:8089` and go to **Settings**, **Network**:

- **Connection**: the link in use and its interface, for example `Ethernet (eth2), Wi-Fi standing by`.
- **IP address**, **Subnet mask**, **Gateway** and **MAC address** of that link.
- **Ethernet**: the port or USB adapter, whether a cable is in, and its address.
- **Wi-Fi**: `Connected to <SSID>` with the address, or `Not connected`.

The legacy web UI (`http://<YOUR_HUB_IP>:8089/index.html`) shows the same in its **Network** view.

### Configuring IP Assignment (DHCP vs. Static IP)

You can configure IP assignment in the web app under **Settings**, **Network**, **Ethernet and IP address** (**Network Configuration** in the legacy web UI)

The settings are stored on the Hub in `/data/harmony/ethernet.conf`, one `KEY=value` per line: `ETH_ENABLED` (`1` or `0`; with `0` the USB port stays in device mode), `ETH_FALLBACK_WIFI` (`1` or `0`; with `0` a lost Ethernet link does not move the address to Wi-Fi), `ETH_MODE` (`dhcp` or `static`), `ETH_IP`, `ETH_NETMASK`, `ETH_GATEWAY` and `ETH_DNS` (one or several servers, separated by commas or spaces), and `USB_WIFI_SETUP` (`1` or `0`, Wi-Fi setup over USB, section 5). Without the file the Hub uses Ethernet with DHCP, falls back to Wi-Fi, and offers the USB setup.

**A new fixed address is tried before it is kept**, on Ethernet and on Wi-Fi. The Hub keeps it once its gateway answers, or once you open the Hub at the new address. Without either in 2 minutes, or when another device already uses the address, the Hub goes back to its previous settings by itself, and **Settings**, **Network** says so. With **Save** the trial waits for the next start. Without a gateway in the settings, open the Hub at the new address within the 2 minutes. During the trial the previous settings are in `ethernet.conf.trial` (`ethernet.conf.prev` while the trial waits for the next start); a Hub that loses power meanwhile starts with them. `/tmp/harmony-network.log` has the details.

> [!TIP]
> **Static IP Recommended**: Configuring a **Static IP** matching your Hub's Wi-Fi IP address provides zero-drop failover. When you plug in or unplug the Ethernet cable, the Hub switches interfaces and announces its MAC via Gratuitous ARP without waiting for a DHCP server lease.

---

## 4. REST API Endpoints

The network subsystem exposes full diagnostic and configuration REST endpoints:

### GET `/api/network-status`
Returns live status for both Ethernet and Wi-Fi interfaces, USB host mode, and active routing

### POST `/api/ethernet-save` (or `/ethernet`)
Saves the Ethernet settings and, with `"apply": "apply"`, applies them without a reboot. Every save
replaces the whole file: send all fields (API.md 8.3)

The fields are `eth_enabled`, `eth_fallback_wifi`, `eth_mode` (`dhcp` or `static`), `eth_ip`,
`eth_netmask`, `eth_gateway`, `eth_dns` and `usb_wifi_setup` (the only one that keeps its stored
value when left out; the web UI has no control for it yet). In `static` mode an address that
cannot work is refused with `400` and nothing is saved.

### Wi-Fi: GET `/api/wifi-scan`, POST `/api/wifi-test`, POST `/api/wifi-save` (or `/wifi`)
Scan for networks, test a network and its password, and save the Wi-Fi settings (API.md 8.2)

---

## 5. Setting the Wi-Fi over USB (Hub on no network)

When the Hub is on no network (a new router, a changed Wi-Fi password, a move) and you cannot
reach the web UI, set the Wi-Fi from a computer over USB, as the stock firmware allowed:

1. Connect the Hub's micro-USB port to the computer with a data cable, in place of its power
   supply (or Ethernet adapter): the Hub starts with the computer as its power source. The
   computer must be connected while the Hub starts (see Limits below).
2. Wait about a minute for the Hub to start.
3. Run, with Python 3.13 or newer:

   ```bash
   python tools/set_wifi_usb.py --status
   python tools/set_wifi_usb.py --ssid "YourNetworkName"     # asks for the password
   python tools/set_wifi_usb.py --ssid "Guest" --encryption NONE
   ```

   The Hub tries the network first, for up to about 15 s. When it works, the settings are saved
   and the tool prints the Hub's new address (the web UI is then at `http://<address>:8089/`).
   When it does not, the Hub keeps its previous Wi-Fi settings and the tool prints the reason
   (wrong password, network not found, a value the Hub cannot use). The password can also come
   from the environment variable `HARMONY_WIFI_PASS`. For 2 minutes after such an attempt
   `--status` shows it as the last attempt and the Hub as back on its previous network. Right
   after Windows set the USB device up again, the Hub may not answer for about a minute: the
   tool then opens the device again and retries for up to 60 s.
4. Put the power supply (or the Ethernet adapter) back: the Hub starts again on its network.

On Linux the user needs read and write access to the Hub's USB device node (or run the tool with
`sudo`; the udev rule is in [`FIRST_INSTALL_HUB.md`](FIRST_INSTALL_HUB.md), Prerequisites);
Windows and macOS need no driver. `python tools/root_hub_usb.py --skip-fw-check
--wifi-only --no-reboot --wifi-ssid "YourNetworkName"` does the same, with extra LAN checks.

Only the Wi-Fi network (and, on a Hub with no `authorized_keys` file, an initial Ed25519 SSH
public key via `python tools/set_wifi_usb.py --ssh-key <pubkey>`) can be set this way: the Wi-Fi
password is never sent back, a key installed over USB can be replaced over USB only until
`authorized_keys` is changed (or the setup service or Hub restarts), any other existing
`authorized_keys` cannot be overwritten over USB, and every other request of the stock USB protocol (boot trigger, factory
reset, firmware) is refused. The same works in the Hub's emergency boot mode (after more than five
failed boots) and after a hardware factory reset on Linux 6.18.

Like the stock firmware, the Hub answers any computer on its USB port without a login: it can
read the network name and address and set another network (each failed attempt takes the Hub off
Wi-Fi for about 12 s). To turn the USB setup off, clear the "Wi-Fi setup over USB" switch in
the web UI (Network page; in the legacy web UI it sits in the Ethernet & IP settings and is
saved with them), send `"usb_wifi_setup": false` with `POST /api/ethernet-save` (API.md 8.3),
or put `USB_WIFI_SETUP=0` in
`/data/harmony/ethernet.conf`. Requests are then refused at once; from the next start of the Hub
services or boot `hub_usbwifi` is not started and the boot does not wait for a computer (so
Ethernet over USB always starts). With it off and no Wi-Fi network, the way back is an Ethernet
adapter (with Ethernet over USB on) or a factory reset.

### Limits
- **USB port mode**: the Hub's one USB port is either a USB device (this setup) or a USB host
  (Ethernet over USB), and it can switch to host mode only, not back, until the next restart. At
  boot, with Ethernet over USB on (the default), the Hub waits for a computer on the port: the
  sign is `usbhid` connecting to `hub_usbwifi` a second time, which it does when a computer sets
  the USB device up. Then the port stays a USB device for that boot and Ethernet over USB is not
  started (`/tmp/harmony-network.log` says so). The wait is 6 s, or 20 s once the USB device
  controller has counted interrupts (`/proc/udc`); interrupts alone never keep the port a device,
  so an adapter or a charger always ends in host mode as before, at most 20 s later. A computer
  plugged in after that is not seen until the Hub is restarted with the computer connected. With
  Ethernet turned off in the settings, and on the Harmony Pro 2400 (onboard Ethernet), the port is
  always a USB device; with `USB_WIFI_SETUP=0` the boot does not wait at all. The mode decided is
  kept in `/tmp/harmony_usb_port_mode`: a restart of the Hub services starts `usbhid` again only
  in device mode.
- **2.4 GHz WPA/WPA2 pass phrase or open networks only** (`WPA2-PSK`, `WPA-PSK`, `NONE`): WEP,
  enterprise (`WPA-EAP`, `WPA2-ENTERPRISE`) and any other encryption value are refused.
  The network is saved with `scan_ssid=1`, so hidden networks work too.
- The Hub must be close enough to the access point: the test needs the connection to come up
  within about 12 s. The address comes from DHCP (or the static address in the Ethernet
  settings) and can take a few more seconds.

### How it works
The stock firmware's `/usr/bin/usbhid` (still started by the stock boot script) presents the Hub
as the USB HID device `046D:C129` (`046D:C132` on the Pro) and passes the 64-byte reports to a
program on `127.0.0.1:16716`: stock that was `hal`, which harmony-ng does not run. `init.sh`
starts `hub_usbwifi` (a `hub_util` applet, `payload/source/usb_wifi.c`) there instead. It speaks
the stock file protocol for one virtual file, `/sys/wifi/connect`:

- the stream starts with one connection type byte from `usbhid` (`0x06`), then 64-byte frames
  both ways;
- a request is `FF <command> <sequence> <parameter count> <parameters>`: open `0x01` (path, mode
  `W` or `R`, size), write `0x03` (handle, frame count, then the data frames
  `<flags> <length> <data>`), read `0x04` (handle, frames wanted), close `0x07`, ping `0x00`;
- an answer is `FF <command> <sequence | 0x80> ...`; a refusal is `FF <command> FF 01 01 <code>`
  (byte 2 is `0xFF`): `0x0B` for any other file or command, `0x0C` for a request it cannot parse,
  `0x04` for an unknown handle;
- writing `ssid,<name>\npassword,<password>\nencryption,<WPA2-PSK|WPA-PSK|NONE>\n` sets the
  network; the write is answered when the attempt has ended, always with success once the request
  was understood, and the result is in the status;
- reading returns `key,value` lines: `ssid`, `encryption`, `password` (always empty),
  `connect_status` (`connected`, `inactive`, `connecting`, or `failed` for 2 minutes after a failed
  USB attempt), `ip_address`, `error_code` (`none` or the reason), `last_attempt`, and
  `firmware,harmony-ng`.

The Wi-Fi test and save are the same code as the web UI's (`payload/source/wifi_config.c`), and one
test runs at a time across the web UI and USB. A Hub with no network stored runs no
`wpa_supplicant` (it cannot start without its file): the test starts it on the network being
tried. On failure each Wi-Fi file gets its previous content back, or is removed when there was
none. While a test runs, copies of the previous files and a mark are kept on flash next to them
(`/etc/wpa_supplicant*.pretest`): a test cut short by a kill or a power cut is undone when
`hub_daemon` or `hub_usbwifi` starts next. Each attempt is logged in `/tmp/harmony-init.log`
(network name and result, never the password). On the Hub, `/data/harmony/bin/hub_usbwifi --status`
prints what the computer reads, and `/tmp/harmony_usbwifi.state` counts the connections from
`usbhid` (it connects again each time a computer configures the device).

---

## 6. Troubleshooting & Diagnostics

### Checking Interface Status via SSH
```bash
# Check routing table and active interface
route -n

# Check physical link carrier (1 = cable connected, 0 = unplugged)
cat /sys/class/net/eth2/carrier

# Inspect kernel messages for USB and Ethernet adapter
dmesg | grep -E 'ehci|r8152|usbnet|asix'

# View network manager watchdog logs
cat /tmp/harmony-network.log

# Show the Ethernet settings in use and the active link (interface:state:address)
/data/harmony/network_manager.sh status

# Apply /data/harmony/ethernet.conf after a change made by hand
/data/harmony/network_manager.sh apply
```

### Offload Check
If connecting over Ethernet shows successful TCP handshakes but hangs on data reception, ensure `eth_fix` has executed:
```bash
/data/harmony/bin/hub_util eth_fix eth2
# Expected output: [+] eth2: TX checksum offload disabled
```
This is automatically handled by `start_usb_eth.sh` and `network_manager.sh`.
