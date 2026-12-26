<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo_dark.png">
    <img src="docs/images/logo.png" alt="Harmony-NG logo" width="400">
  </picture>
</p>

[![GitHub Release](https://img.shields.io/github/v/release/Harmony-NG/harmony-ng?style=for-the-badge)](https://github.com/Harmony-NG/harmony-ng/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/Harmony-NG/harmony-ng/ci.yml?branch=main&style=for-the-badge&label=CI)](https://github.com/Harmony-NG/harmony-ng/actions/workflows/ci.yml)
[![GitHub Downloads](https://img.shields.io/github/downloads/Harmony-NG/harmony-ng/total?style=for-the-badge)](https://github.com/Harmony-NG/harmony-ng/releases)
[![GitHub Discussions](https://img.shields.io/github/discussions/Harmony-NG/harmony-ng?style=for-the-badge)](https://github.com/Harmony-NG/harmony-ng/discussions)
[![Discord](https://img.shields.io/discord/1577466025832742963?style=for-the-badge&logo=discord&logoColor=white&label=Discord&color=5865F2)](https://discord.gg/jRBYkZa4sG)

Independent, open-source local control firmware and companion suite for the **Logitech Harmony Hub**, the **Harmony touchscreen remotes** (Elite, Ultimate, Ultimate One, Ultimate Home, 950, Touch), **Harmony Companion**, and **Harmony Smart Control** remotes. Restores the core universal remote and smart home functions locally, with zero cloud dependency, after Logitech's end-of-life (EOL).

Harmony-NG 4.0.0 brings a **custom modern Linux 6.18 LTS kernel**, upstream wireless with **WPA3-Personal (SAE)**, **USB Wi-Fi 5 (5 GHz)** support, upstream USB Ethernet drivers, a shared C library, and local control extended through community plugins and Home Assistant MQTT integration.

<div align="center">
  <table>
    <tr>
      <td width="65%" align="center">
        <b>Harmony-NG Web App</b><br>
        <i>Served by the Hub itself, live over WebSocket</i><br><br>
        <img src="docs/images/webapp_device.png" alt="A device's remote in the Harmony-NG web app" width="100%">
      </td>
      <td width="35%" align="center">
        <b>Harmony Touchscreen Remote</b><br>
        <i>Real-time native framebuffer UI (240x320 RGB565)</i><br><br>
        <img src="docs/images/elite_remote.png" alt="Harmony Remote Interface" width="220px">
      </td>
    </tr>
  </table>
</div>

---

## 🚀 Quick Start & Installation

Setting up Harmony-NG takes just a few minutes. Pre-built release bundles containing all binaries, kernel images, scripts, and deployment tools are ready on the [**Releases Page**](https://github.com/Harmony-NG/harmony-ng/releases) — **no compilation required**.

**Install**: download the installer app of your system from the [**Releases Page**](https://github.com/Harmony-NG/harmony-ng/releases) (`harmony-ng-installer-v<version>-windows-x64.zip`, `-macos-arm64.zip`, `-macos-x64.zip` or `-linux-x64.tar.gz`), unpack it and open the app. It brings its own Python: nothing to install. It is not signed: [how to open it the first time](docs/FIRST_INSTALL_HUB.md#the-installer-app). The command-line tools below do the same and stay the reference.

| Target | Installation Guide | Requirements |
| :--- | :--- | :--- |
| **Harmony Hub** | [**Harmony Hub Installation Guide**](docs/FIRST_INSTALL_HUB.md) | Standard Hub (`046D:C129`) + Micro-USB data cable (or over Wi-Fi when the PC never sees it on USB), or Pro 2400 (supported & tested; PoE/RJ45 Ethernet, rooted over LAN via `tools/root_hub_lan.py`; USB port is power-only), PC (Windows, macOS, or Linux); the command-line tools need Python 3.13 or newer, the installer app brings its own |
| **Harmony Touchscreen Remotes** | [**Harmony Remote Installation Guide**](docs/FIRST_INSTALL_REMOTE.md) | Harmony Elite, 950, Ultimate or Pro 2400 Remote (Skin 116), Micro-USB cable, PC with Python 3.13 or newer *(tested on a Harmony Ultimate, 2013; Ultimate Home, Touch and Pro 2400 supported, untested on physical hardware)* |
| **Harmony Companion & Smart Control** | [**RF Remotes Guide**](docs/REMOTE.md#harmony-companion--smart-control-screenless-remotes) | Harmony Companion or Smart Control remote; pairs directly over 2.4 GHz RF (no USB connection or rooting needed) |
| **Android Companion App** | [Download APK from Releases](https://github.com/Harmony-NG/harmony-ng/releases) | Android phone or tablet (Android 6 or newer); still has the legacy web UI, and the web app also works in the phone's browser; with authentication on, the app keeps an access token, never your password ([details](docs/FIRST_INSTALL_HUB.md#5-accessing-the-web-app--android-app)) |
| **Web App** | Pre-installed on Hub at `http://<hub-ip>:8089` ([tour](#-web-app)); the legacy web UI stays at `/index.html` | Chrome or Edge 111, Firefox 114, Safari or iOS 16.4, or newer |
| **Ethernet Setup** | [**Ethernet & Network Guide**](docs/ETHERNET_AND_NETWORK_SETUP.md) | OTG Micro-USB Ethernet adapter (Standard Hub). Pro 2400: onboard RJ45/PoE supported on stock kernel and Linux 6.18 (`CONFIG_NET_DSA_TAG_AR9331`) |
| **Plugins & Marketplace** | [**Plugin Architecture & Guide**](docs/PLUGINS.md) | Community plugins (Android TV, Samsung TV, LG webOS, Sony Bravia, Roku ECP, PS5 Wake, Switch 2 Wake, Wake-on-LAN) via 1-click marketplace |

### 3-Step Hub Setup Workflow

`python tools/install_hub.py` runs the three steps below in one command (root, stock backup, Linux 6.18, deploy, check): see [One command](docs/FIRST_INSTALL_HUB.md#one-command).

1. **Step 1: Root Hub** (Standard Hub over USB HID, or over LAN when it never shows up on USB; Pro 2400 over LAN):
   Connect a Standard Hub to your PC via Micro-USB and run:
   ```bash
   python tools/root_hub_usb.py --wifi-ssid "YourNetworkName"   # asks for Wi-Fi password
   # Or if already connected to your network:
   python tools/root_hub_usb.py --hub-ip <YOUR_HUB_IP>
   ```
   On a **Harmony Pro 2400** (power-only USB, PoE/RJ45 Ethernet; supported and tested), factory-reset first and root over LAN instead:
   ```bash
   python tools/root_hub_lan.py <YOUR_HUB_IP>
   ```
   A **Standard Hub that never enumerates on USB** can also root over LAN: factory-reset it, join Wi-Fi with the official Harmony app's "Set up a new hub" (quit when it hangs at Logitech login — do not sign in), then run the same `root_hub_lan.py <YOUR_HUB_IP>`. The LAN tool needs an unprovisioned Hub. See the [installation guide](docs/FIRST_INSTALL_HUB.md#step-23-lan-rooting-harmony-pro-2400-or-a-standard-hub-that-will-not-enumerate-on-usb).

   The USB tool (`root_hub_usb.py`) verifies official firmware, saves `/cache` and `/data` as a tar in `backups/`, installs Dropbear SSH with an Ed25519 key, and enables permanent SSH access. The LAN tool (`root_hub_lan.py`) installs Dropbear SSH with an Ed25519 key (session-only on Pro 2400 until `deploy_hub.py` or `install_kernel6.py` runs) and saves a partition backup; SSH runs key-only when a valid key is present, with Hub `unitid` password fallback when no key is set.

2. **Step 2: Transition to Linux 6.18 LTS System**:
   Run the automated kernel 6 installer from your PC:
   ```bash
   python tools/install_kernel6.py <YOUR_HUB_IP>
   ```
   The installer saves the stock flash partitions as images in `backups/<hub>-<date>/` (keep that folder: `rollback_kernel6.py` needs it), stages the compressed SquashFS rootfs, writes the Linux 6.18 LTS kernel, merges the data and cache partitions into one ~10 MB storage partition, restarts into the modern kernel, and deploys Harmony-NG 4.0.0. *(Hubs already running Harmony-NG 3.x also upgrade with this single command).*
   The Hub's front light shows each step: red and green taking turns while the installer works (fast: flash is being written, do not unplug), green flashing slowly while the new system starts, then steady green. Every state of the light: [docs/HUB_LED.md](docs/HUB_LED.md).

3. **Step 3: Open the Web App**:
   Open `http://<YOUR_HUB_IP>:8089` in your browser. Add devices (**Devices**) and activities (**Activities**), and pair remotes and Bluetooth devices (**Settings**, **Remotes** and **Bluetooth**). Later updates install over the air (OTA) from **Settings**, **Hub**. An online update never switches a 3.x Hub to 4: that takes `install_kernel6.py`.

> [!IMPORTANT]
> **Authentication is off after install**: every device on your network is admin on the Hub until you turn it on (web app: **Settings**, **Users and access**, **Require sign-in**). See [API.md, section 11](docs/API.md#11-authentication--security-architecture).

---

## 📱 Web App

The Hub serves the app itself at `http://<YOUR_HUB_IP>:8089`: no account and no cloud. It has four tabs and adapts to phone, tablet and desktop.

<div align="center">
  <table>
    <tr>
      <td width="25%" valign="top" align="center"><b>Remote</b><br><br><img src="docs/images/webapp_remote.png" alt="Remote tab: activities and devices" width="200px"></td>
      <td width="25%" valign="top" align="center"><b>Activities</b><br><br><img src="docs/images/webapp_activities.png" alt="Activities tab: the list of activities" width="200px"></td>
      <td width="25%" valign="top" align="center"><b>Devices</b><br><br><img src="docs/images/webapp_devices.png" alt="Devices tab: infrared, Bluetooth, MQTT and plugin devices" width="200px"></td>
      <td width="25%" valign="top" align="center"><b>Settings</b><br><br><img src="docs/images/webapp_settings.png" alt="Settings tab: the list of settings pages" width="200px"></td>
    </tr>
    <tr>
      <td colspan="2" valign="top" align="center"><b>Button map of a Harmony remote</b><br><br><img src="docs/images/webapp_button_map.png" alt="Button map editor of a Harmony Elite" width="100%"></td>
      <td colspan="2" valign="top" align="center"><b>Plugin marketplace</b><br><br><img src="docs/images/webapp_plugins.png" alt="Plugin marketplace" width="100%"></td>
    </tr>
  </table>
</div>

- **Remote**: start or switch an activity and control it: transport keys, D-pad, volume and channels, number pad, colour keys, and a keyboard and touchpad for Bluetooth hosts.
- **Activities**: a step-by-step editor (name and icon, devices and roles, inputs, buttons, review) and a preview of what a switch between two activities sends.
- **Devices**: add infrared, Bluetooth, MQTT, plugin and combined devices, learn or look up codes, and test them. Tools: IR lab, Bluetooth keyboard, capture monitor.
- **Settings**: Hub and updates, remotes and their button maps, Bluetooth, integrations (MQTT, Home Assistant), network, plugins, users and access, backup, system.

System, dark, light and signature themes; English, German, French, Dutch, Spanish, Italian and Norwegian (Bokmål and Nynorsk).

**Legacy web UI**: still at `http://<YOUR_HUB_IP>:8089/index.html` until the new app replaces it fully ([parity report](docs/PARITY_REPORT.md)). Each links to the other: **Settings**, **App**, **About** in the app, **New app** in the header of the legacy web UI. The Android companion app still uses the legacy web UI; its successor is on the [roadmap](docs/ROADMAP.md#phase-5-one-app).

---

## Architecture Overview

```
                      +-----------------------------------+
                      |              Clients              |
                      |  - Web app (Svelte 5, TypeScript) |
                      |  - Legacy web UI (/index.html)    |
                      |  - Android companion (Capacitor)  |
                      |  - Home Assistant, scripts        |
                      +-----------------+-----------------+
                                        | HTTP REST & WebSockets
                                        v
+---------------------------------------+---------------------------------------+
|  Harmony Hub (Atheros AR9330 SoC - MIPS32 Linux 6.18 LTS)                     |
|                                                                               |
|  [Base OS & Kernel 6.18]                                                      |
|   ├── Own Device Tree on upstream ar9331.dtsi + Ramoops                       |
|   ├── Own drivers: harmony_cc2544, harmony_i2s, harmony_pimento               |
|   ├── Device Tree EHCI USB 2.0 Host (480 Mbps) + upstream USB Ethernet       |
|   ├── Upstream mac80211 + wpa_supplicant 2.11 (WPA3-SAE & USB Wi-Fi 5)       |
|   ├── SquashFS XZ rootfs + JFFS2 writable overlay (unified 10MB partition)    |
|   └── Kernel futex support (zero CPU spinning in pthread cond_timedwait)      |
|                                                                               |
|  [hub_daemon] (Lean Native C Micro-Daemon & Master select() Loop)             |
|   ├── Non-blocking select() event loop, supervised by init.sh                 |
|   ├── Static web server: web app (/app/), legacy web UI (/index.html)         |
|   ├── REST JSON API (/api/status, /api/inventory, /api/activities)            |
|   ├── WebSocket Server (/ws - live status & bidirectional button streaming)  |
|   ├── Activity Orchestrator (interlocks, start/stop step queues, delays)      |
|   └── IR Engine (ir_i2s.c / ir_encoder.c, through custom DMA I2S driver)      |
|  [hub_rf]      CC2544 RF daemon on /dev/rfspi (Report 0x12/0x20, 6 slots, ACKs)|
|  [hub_btstack] BTstack Bluetooth HID daemon (HCI_CHANNEL_USER, isolated UART) |
|  [plugins]     Supervised community micro-daemons via non-blocking UNIX socket|
+---------------------------------------+---------------------------------------+
                                        | 2.4GHz RF (CC2544 Mode 1 / Reports 0x12 & 0x20)
                     +------------------+------------------+
                     |                                     |
                     v                                     v
+---------------------------------------+ +---------------------------------------+
|  Harmony Touchscreen Remotes          | |  Harmony Companion & Smart Control    |
|   ├── Framebuffer UI (remote/*.c)     | |   ├── CR2032 coin cell, screenless    |
|   ├── Touch & physical controls       | |   ├── eQuad HID keyboard & consumer   |
|   └── Low-power CC2544 transceiver    | |   └── Direct Hub IR/BT/MQTT dispatch  |
+---------------------------------------+ +---------------------------------------+
```

---

## Subsystem & Feature Comparison (Harmony-NG vs. Stock Logitech Software)

The table below details every major functional component for both the **Harmony Hub** and the **Harmony touchscreen remotes**, comparing Harmony-NG with the original factory software stack:

### Harmony Hub

| Dimension | Stock Logitech Firmware | Harmony-NG Custom Firmware |
| :--- | :--- | :--- |
| **Cloud Dependency** | **100% Mandatory**: Requires Logitech AWS cloud servers for account authentication, provisioning, configuration sync, and unbricking. Bricked once servers go offline. | **No Cloud**: Fully autonomous local operation. No account, no cloud service and no telemetry. The Hub contacts an NTP server and, for updates, plugins and code databases, GitHub. |
| **Kernel & Base OS** | **End-of-Life Linux 2.6.31 (2011)**: Ancient vendor kernel without Device Tree, monolithic Lua 5.1 runtime consuming 12–16 MB RAM and 15–30% CPU, guarded by aggressive watchdog (`/usr/bin/watchdog`). | **Modern Linux 6.18 LTS Kernel**: Custom AR9330 port with an own device tree on the upstream AR9331 description, kernel futexes, SquashFS XZ rootfs + writable overlay, single ~10 MB storage partition, and a daemon supervisor loop in `init.sh`. |
| **Web & App Interface** | **Cloud-Mediated Mobile App**: iOS/Android app routes all initial discovery and setups through remote AWS endpoints. Local WebUI was completely removed in v4.x. | **Local Web App & Android App**: Svelte 5 app served directly from Hub flash (gzip-compressed) at `/app/`, the default page of the Hub: four tabs (Remote, Activities, Devices, Settings), phone to desktop layouts, dark and light themes, eight languages and live updates over WebSocket. The legacy web UI stays at `/index.html`, and the Capacitor Android companion app still uses it. Optional sign-in with user accounts (admin/operator roles) and access tokens. See [Web App](#-web-app). |
| **Networking & Wi-Fi** | **Wi-Fi 2.4 GHz Only (WPA2)**: Restricted to 802.11b/g/n wireless. Micro-USB port locked to device gadget mode (USB serial / HID). No Ethernet support. | **Dual Network (Wi-Fi + Ethernet) & WPA3**: WPA3-Personal (SAE) + WPA2 via upstream mac80211 and `wpa_supplicant 2.11`. Supports optional **USB Wi-Fi 5 (802.11ac / 5 GHz)** adapters (fixed list), with a return to the built-in radio when unplugged. Ethernet over a USB adapter on the Standard Hub (Device Tree EHCI USB host mode). Pro 2400 onboard Ethernet (`eth1`, PoE): supported on stock kernel and Linux 6.18 (`CONFIG_NET_DSA_TAG_AR9331`). Link-state failover and unified static IP handover. See [Ethernet & Network Setup Guide](docs/ETHERNET_AND_NETWORK_SETUP.md). |
| **Ethernet Subsystem** | **Zero / Unsupported**: No Ethernet hardware on standard Hub; Pro 2400 locked to factory network configuration. | **Native In-Tree USB Host & Ethernet**: High-Speed (480 Mbps) USB 2.0 host controller probed natively via Device Tree on Linux 6.18 (retiring legacy `/dev/mem` `register_ehci` hacks). Upstream kernel drivers (Realtek RTL8152/8153, ASIX, CDC-Ethernet), no `eth_fix` needed. |
| **IR Transmission** | **HAL Subsystem**: Closed-source `hal` binary driving proprietary I2S kernel driver, restricted to fixed cloud database code sets. | **Own I2S IR Engine**: Own kernel driver (`harmony_i2s.c`) and userspace engine (`ir_i2s.c` / `ir_encoder.c`). Supports raw Pronto hex, Harmony raw timings, NEC family, Sony, RC5, RC5x, Sharp, Samsung, Toshiba, GoVideo, Roku, Saitek, Cambridge, and Sky 28 Bit keycodes across Port 1, Port 2, or front blaster. Hardware learning receiver with one-shot and continuous capture modes. |
| **Bluetooth Engine** | **BlueZ 4 Stack**: Legacy BlueZ daemon with heavy D-Bus overhead, prone to random disconnections and pairing drops. | **BlueKitchen BTstack**: Exclusive `HCI_CHANNEL_USER` socket access, persistent pairing table, media keys, and automatic reconnect scripts. |
| **RF Remote Engine** | **Proprietary eQuad Protocol**: Managed by `hal_hub` via `/dev/rfspi`. Locked to stock remote pairings and cloud IDs. | **Own CC2544 Driver**: Direct `/dev/rfspi` SPI Report `0x12` & `0x20` framing with ACK tracking, dynamic pairing, instantaneous bidirectional synchronization across **6 RF remote slots** (touchscreen remotes, Companion, Smart Control), with MQTT event mirroring. |
| **Activity Orchestration** | **Rigid Cloud Sequences**: Static power macros compiled in the cloud. Out-of-sync devices require stepping through mobile "Fix It" wizards. | **Stateful C Orchestrator**: `orchestrator.c` builds each switch from the leaving and entering activities, manages device interlocks, step queues, power delays, hold actions, and emits live WebSocket and MQTT progress feeds. |
| **Smart Home & Automation** | **Cloud Skill & Deprecated XMPP**: Local XMPP blocked in firmware v4.15.206. Cloud skills face deprecation. | **Native Bidirectional MQTT**: Built-in MQTT client with Home Assistant MQTT Auto-Discovery (activity `select`, `sensor`, and `button` entities). Full REST & WebSocket API, mDNS discovery (`_harmony-ng._tcp`), and an optional Logitech protocol layer (port 8088 with SSDP). |
| **C Library & Updates** | **uClibc 0.9.30.1**: Shared vendor C library; firmware updates from Logitech servers only. | **Shared C library**: the binaries link the root file system's shared uClibc-ng (1.0.59, Bootlin 2026.08-1 toolchain) instead of each carrying a static copy; BusyBox 1.36.1 in the root file system; Ed25519-signed OTA updates (stable and beta; nightly, pull request and branch builds signed with a development key). |
| **Storage & Recovery** | **Flash Wear & Brick Risk**: Split 5MB `/data` and 5MB `/cache` partitions prone to exhaustion. Unmonitored writes to JFFS2 flash. | **Merged Partition, Optional USB Stick, Recovery**: Single merged ~10 MB storage partition. Runtime logs/PIDs in tmpfs. Optionally the Hub moves its data and cache to a USB stick (see below). Emergency mode (Wi-Fi and SSH only) after more than 5 failed boots, a fallback boot of the 6.18 system, factory reset with the Pair button held 5 s at boot, and the hardware watchdog. |
| **Extensibility & Plugins** | **Zero / Closed**: No plugin or custom driver support. Restricted to stock cloud code sets. | **Plugin System & 1-Click Marketplace**: Supervised community micro-daemons (TV remotes, Roku ECP, PS5 and Switch 2 wake, Wake-on-LAN) run directly on the Hub with zero flash wear (UNIX domain socket IPC) and custom catalog support. See [Plugin Guide](docs/PLUGINS.md). |

### Harmony Touchscreen Remotes

| Dimension | Stock Logitech Firmware | Harmony-NG Custom Firmware |
| :--- | :--- | :--- |
| **GUI & Display Engine** | **Monolithic Lua GUI**: `luadraws` + `luaworks` taking 30+ seconds to boot, heavy memory footprint, closed stock assets. | **Native Framebuffer GUI**: `remote_ui.c` rendering directly to `/dev/fb0` (240x320 16-bit RGB565) in under 2 seconds. Anti-aliased bitmap fonts (built in, or per theme as `.faa` files converted from TTF on the build host) and selectable themes. |
| **Touch & Physical Controls** | **Vendor Input Handlers**: Custom event pipes dependent on stock daemons. | **Direct Linux Input Multiplexing**: Linux `/dev/input/event0` (physical buttons), `/dev/input/event1` (motion sensor) and `/dev/input/event2` (touch digitizer), with hold events sent while a key stays down. |
| **Hub Synchronization** | **Desktop USB Sync Required**: Updating button maps or activities required connecting the remote via USB to a PC running MyHarmony. | **Over-the-Air RF Sync**: Over-the-air synchronization over 2.4 GHz CC2544 RF using Report `0x20` protocol. Screen updates state immediately when an activity starts in the web app or HA. |
| **Battery Life & Power Management** | **High Drain**: Accelerometer polled continuously at 50 Hz, unconfigurable button backlight draining battery in ~24–48 hours. | **Multi-Tier Power Optimization**: LIS3DH accelerometer on its stock motion interrupt (powered down when tilt wake is off), night-mode button backlight scheduler, and configurable screen timeouts. |
| **Offline Autonomy** | **Hub-Dependent Lockout**: Shows a persistent spinning gear / connection error screen if Hub is out of range or offline. | **Autonomous Cached Operation**: Operates smoothly offline from cached device profiles and button maps, with on-screen diagnostic settings and pairing tools. |

---

## 🌟 Key Architectural Innovations in Harmony-NG 4.0.0

### 1. Custom Modern Kernel (Linux 6.18 LTS)
Harmony-NG 4.0.0 completely replaces the 15-year-old vendor Linux 2.6.31 kernel with a clean, custom port of **Linux 6.18 LTS** tailored for the Atheros AR9330 (MIPS 24Kc big-endian):
- **Own Device Tree**: Board hardware described in `build/kernel6/ar9330_logitech_harmony-hub.dts` on top of the upstream `ar9331.dtsi`, including memory ranges, GPIOs, SPI chip-selects, UARTs, and ramoops persistent panic logging.
- **Own Drivers** (`build/kernel6/drivers`, GPL-2.0, with the stock interfaces):
  - `harmony_cc2544.c`: Dedicated SPI driver for the Texas Instruments CC2544 2.4 GHz RF transceiver, implementing Report `0x12` and Report `0x20` protocol framing with hardware interrupt handling.
  - `harmony_i2s.c`: DMA-driven I2S infrared transmitter and receiver replacing the proprietary vendor `ath_i2s`.
  - `harmony_pimento.c`: Front-panel multi-color LED and pairing button handler. What each light means: [docs/HUB_LED.md](docs/HUB_LED.md).
  - `harmony_bootstate.c`: U-Boot-NG's boot state (boot count, "reboot fastboot") for the Linux side.
- **Kernel Patches**: the kernel carries seven own patches (`build/kernel6/patches/`).
- **Flash Repartitioning & SquashFS Overlay**: Merges the legacy split 5MB `/data` and 5MB `/cache` partitions into a unified **~10 MB JFFS2 writable partition**, mounted as an overlay on top of an XZ-compressed SquashFS root filesystem.
- **Kernel Futex Support**: True kernel-level fast userspace mutexes (`futex`), enabling zero-CPU condition waits (`cond_timedwait`) and thread synchronization without busy-polling.

### 2. Modern Wireless Stack, WPA3 & USB Wi-Fi 5
- **Upstream mac80211 & wpa_supplicant 2.11**: Replaces ancient vendor wireless drivers with modern upstream mac80211 cipher acceleration and `nl80211` driver interfaces.
- **WPA3-Personal (SAE) Support**: Connects securely to modern WPA3-Personal networks as well as mixed WPA2/WPA3 networks.
- **USB Wi-Fi 5 Adapter (optional)**: with the switch on (web app: **Settings**, **Network**), a supported adapter (MT7610U, MT7612U, RTL8811AU/8812AU/8821AU/8811CU/8821CU/8812BU/8822BU) plugged in at boot becomes the Hub's Wi-Fi, with 5 GHz. The adapter is looked for only at boot. Its drivers and firmware are a package the Hub downloads from its update source by itself when the switch is turned on, and updates keep ([KERNEL_PACKAGES.md](docs/KERNEL_PACKAGES.md)). The USB port then stays in host mode: no Wi-Fi setup over USB and no USB network, and an Ethernet adapter or USB stick needs a USB hub.
- **Fallback Networks**: the Hub keeps a prioritized list of stored networks. If the adapter is unplugged, the Hub goes back to its built-in 2.4 GHz radio within seconds (the Wi-Fi link is down while the drivers swap), on the networks it has stored. With the adapter in, the built-in radio is not loaded.
- **Offline Wi-Fi Setup over USB**: If the Hub is moved to a new network and cannot connect, connect it to a computer over USB, start the Hub there, and set Wi-Fi with `python tools/set_wifi_usb.py --ssid "YourSSID"` (in a release bundle without that tool, v4.0.0 beta-3 and older: `python tools/root_hub_usb.py --skip-fw-check --wifi-only --no-reboot --wifi-ssid "YourSSID"`). Not available with the USB Wi-Fi adapter or USB storage on.

### 3. Native Ethernet & Device Tree USB EHCI
- **Device Tree USB EHCI Host Controller**: In Linux 6.18, USB 2.0 High-Speed (480 Mbps) host mode is probed natively via Device Tree. This completely retires the legacy Linux 2.6.31 runtime `/dev/mem` syscall table patch (`register_ehci`).
- **Upstream USB Ethernet Drivers**: Upstream kernel drivers (Realtek RTL8152/8153, ASIX AX88772/AX88179, CDC-Ethernet), no `eth_fix` needed (see the [Ethernet guide](docs/ETHERNET_AND_NETWORK_SETUP.md) for which adapters are tested on Linux 6.18). This retires the legacy `eth_fix` ioctl tool and eliminates all out-of-tree binary `.ko` modules.
- **Hardware Link Failover**: When Ethernet is plugged in, default routes and subnet traffic switch immediately to the wired link (`eth2` on Standard Hub; `eth1` on Pro 2400). If unplugged, the network subsystem seamlessly falls back to Wi-Fi (`ath0`).
- **Unified Static IP Handover**: With static IP configuration, Ethernet and Wi-Fi share the identical IP address. Immediate Gratuitous ARP announcement (`arping -U -A`) ensures zero dropped TCP sessions or Home Assistant disconnections during cable pull.

### 4. Shared C Library
- **Shared uClibc-ng**: the binaries link the root file system's shared uClibc-ng 1.0.59 (Bootlin 2026.08-1 toolchain, 64-bit `time_t`) instead of each carrying a static copy, saving flash and RAM. See [Building from Source](#building-from-source) for the toolchain details.
- **BusyBox 1.36.1** in the root file system (`/bin/busybox`, applet list pruned; `/cache/bin/busybox` links to it).

### 5. Multi-Remote Management (6 RF Slots)
- Up to **6 RF remote slots**:
  - Touchscreen remotes (Elite, 950, Pro 2400, Ultimate family)
  - Screenless RF remotes (Companion, Smart Control)
- Plus one Bluetooth BLE remote (e.g. Homatics B25), with its own map (`bt_remote_map.json`).
- Independent per-slot configuration maps (`/data/harmony/remote_slot<N>_map.json`), one-click mapping duplication, and dedicated per-slot MQTT button event topics.

### 6. Data on a USB Stick (optional)
- From the web app (**Settings**, **System**, **USB storage**) the Hub can move its data and cache to a USB stick (OTG cable). **The stick is erased and formatted (ext4).** The flash then takes almost no writes.
- The USB storage drivers (with `mke2fs`) are a package the Hub downloads from its update source by itself at the set-up ([KERNEL_PACKAGES.md](docs/KERNEL_PACKAGES.md)); updates keep it.
- The stick must stay plugged in: without it the Hub starts in rescue mode. While it is in use the USB port is a host: no Wi-Fi setup over USB, and a USB Ethernet adapter needs a USB hub.
- Turning it off goes back to the flash as it was at the set-up: what changed on the stick since is not on it.

### 7. Memory on 32 MB and 64 MB Hubs
- The 6.18 system works on both 32 MB and 64 MB hubs. Both start a zram swap as a safety margin for peaks; its state shows in the web app (**Settings**, **System**).

---

## 🔌 Local Control & Extensibility (Plugins & Smart Home)

Stock Logitech firmware relied heavily on remote AWS cloud servers to execute IP control and third-party smart home integrations. With the cloud servers shutting down, stock hubs lose this capability entirely.

Harmony-NG restores the core of the stock functions locally and adds plugins, MQTT and an API, without cloud intermediaries:

1. **Lightweight Native C/POSIX Plugins**:
   - Harmony-NG includes an integrated **Plugin Architecture & 1-Click Community Marketplace**.
   - Community-developed micro-daemons run directly on the Hub (communicating over non-blocking UNIX domain sockets) to provide direct, low-latency control of popular IP and Bluetooth devices such as:
     - **Android TV / Google TV**: IP remote protocol.
     - **Samsung TV, LG webOS, Sony Bravia**: TV control over the local network.
     - **Roku ECP**: keypresses over ECP (the address is entered).
     - **PlayStation 5 Wake**: wake over Bluetooth, also from power-off.
     - **Switch 2 Wake**: wake from sleep over Bluetooth LE.
     - **Wake-on-LAN**.
   - Sockets and runtime logs reside in RAM tmpfs with zero internal flash wear. See [Plugin Architecture & Guide](docs/PLUGINS.md) and the [harmony-ng-plugins repository](https://github.com/Harmony-NG/harmony-ng-plugins).

2. **Home Assistant, both ways** (full guide: [`docs/HOME_ASSISTANT.md`](docs/HOME_ASSISTANT.md)):
   - **Harmony-NG integration** ([Harmony-NG/ha-harmony-ng](https://github.com/Harmony-NG/ha-harmony-ng), from Home Assistant's Marketplace): finds the Hub by mDNS and gets every change pushed over the WebSocket. The Hub as a remote with its activities, one remote per device, an event entity per remote for every key, the Hub's IR blasters as Home Assistant infrared emitters, remote battery and sync sensors, and firmware updates ([guide, 1](docs/HOME_ASSISTANT.md#1-the-harmony-ng-integration)).
   - **Home Assistant devices on the Hub** (the bridge, from 4.0.1): lights, switches, fans, covers, media players and an area's scenes and scripts, exported from the integration, become Hub devices: bind them to remote keys and screen buttons, or make them activity steps. Needs sign-in on the Hub and an admin token ([guide, 1.1](docs/HOME_ASSISTANT.md#11-home-assistant-devices-on-the-hub-the-bridge)).
   - **Device state from Home Assistant**: whether a device is on, its input, volume and playing state, for exported entities and for any Hub device you link to an entity ([guide, 1.2](docs/HOME_ASSISTANT.md#12-device-state-from-home-assistant)).
   - **MQTT with Home Assistant auto-discovery**, without custom code: an activity select, sensors and buttons, and every Hub event and command on MQTT topics for automations, Node-RED and other clients ([guide, 2](docs/HOME_ASSISTANT.md#2-home-assistant-mqtt-discovery)).
   - **The Logitech protocol** for Home Assistant's core Harmony integration and Homebridge, unchanged ([guide, 3](docs/HOME_ASSISTANT.md#3-the-logitech-protocol-core-harmony-integration)).

3. **Local Operation & Privacy**:
   - All REST, WebSocket, MQTT, and IR/RF/Bluetooth commands execute entirely on your local network.
   - No account, no cloud service and no telemetry. The Hub contacts an NTP server and, for updates, plugins and code databases, GitHub (the browser also loads code databases and device templates from jsDelivr when you use them).

---

## Supported Remote Hardware

Harmony-NG supports all major Logitech Harmony physical remotes:

1. **Harmony touchscreen remotes: Elite, 950, Pro 2400, Ultimate family (Handheld Remotes with Screen)**:
   - Full native framebuffer UI (`remote_ui.c`) at 240x320 RGB565.
   - Dynamic touch digitizer & physical button mapping.
   - Instant bidirectional RF state sync (time, activities, settings, device browser) over CC2544 Report `0x12`/`0x20`.
   - Two-tier hardware power management (Light and Deep standby with motion wake).
   - Remote settings backup to Hub and over-the-air (OTA) firmware updating.
   - *Harmony Ultimate, Ultimate Home and Harmony Touch share this architecture and are supported by the same binaries (tested on a Harmony Ultimate, 2013).*

   <div align="center">
     <table>
       <tr>
         <td align="center"><b>Activities</b><br><br><img src="docs/images/remote_activities.png" alt="Activities Screen" width="160px"></td>
         <td align="center"><b>Devices</b><br><br><img src="docs/images/remote_devices.png" alt="Devices Screen" width="160px"></td>
         <td align="center"><b>Commands</b><br><br><img src="docs/images/remote_commands.png" alt="Commands Screen" width="160px"></td>
         <td align="center"><b>Settings</b><br><br><img src="docs/images/remote_settings.png" alt="Settings Screen" width="160px"></td>
       </tr>
       <tr>
         <td align="center"><b>Number pad</b><br><br><img src="docs/images/remote_numpad.png" alt="Number Pad Screen" width="160px"></td>
         <td align="center"><b>Favorites</b><br><br><img src="docs/images/remote_favorites.png" alt="Favorites Screen" width="160px"></td>
       </tr>
     </table>
   </div>

2. **Harmony Companion & Harmony Smart Control (Screenless Remotes)**:
   - **Native zero-rooting RF support**: Communicate directly with the Hub via CC2544 2.4 GHz eQuad protocol. No USB connection, rooting, or custom firmware installation required on the remote.
   - Simply put the remote in pairing mode to register it to one of the Hub's 6 remote slots.
   - Real-time decoding of eQuad HID Keyboard (Sub-ID `0x01`) and Consumer Control (Sub-ID `0x03`) frames directly in `hub_rf`.
   - Dispatches mapped IR commands, Bluetooth HID keys, activity switches, and MQTT button events instantly with zero lag.
   - Full per-activity physical button mapping in the web app with custom visual skins (including home automation buttons for Companion).
   - Independent per-slot configuration (`/data/harmony/remote_slot<N>_map.json`, N = 1 to 6), one-click mapping copy between slots, and slot-specific MQTT event topics.

3. **Physical Bluetooth BLE Remotes (e.g. Homatics B25)**:
   - Fully supported via the Hub Bluetooth stack with per-activity button mapping in the web app (**Settings**, **Bluetooth**, **Bluetooth remote**).
   - *Note: When a sleeping BLE remote is pressed, the first button press wakes the remote (showing a red light on the B25) and will drop; the second button press will register once the BLE remote finishes reconnecting to the Harmony Hub.*

4. **Bluetooth keyboards and BLE remotes as inputs**:
   - The Hub has one BLE input slot, the Bluetooth remote slot. Put the BLE remote or keyboard in pairing mode, open **Settings → Bluetooth → Bluetooth remote**, choose **Scan for remotes**, pick the device and pair it. Its buttons are mapped per activity under **Key mapping**.
   - Consumer Control usages (page `0x0C`) that the Hub has no name for are kept as `consumer_0x00ab` (four lower-case hex digits). Map one to a command like any other button, or receive it from Home Assistant or a plugin. Known usages keep their usual names (`home`, `back`, `select`, `play_pause`, `vol_up`, ...).
   - A BLE keyboard paired in this slot sends key reports; only the keys the Hub maps are acted on (text forwarding to a Bluetooth host is not part of this input mode). A keyboard that needs a passkey, Classic Bluetooth input and USB receivers are not supported in this slot.
   - The reverse direction, the Hub typing into a Bluetooth host, is under **Device settings → Bluetooth → Advertised identity**: a host may receive its own Bluetooth name and SDP Device ID (vendor and product id). A host usually keeps what it read while pairing, so pair it again after changing them.

---

### Type with a BLE keyboard

The Hub has one BLE input slot. A keyboard uses the same slot as the Bluetooth remote.
Keep your remote mappings and layers saved while using the keyboard.

1. In **Settings → Bluetooth**, pair the Hub as a keyboard with each receiving host.
   Enable the keyboard page, link each host to a Bluetooth device and include that
   device in the activity that uses it. A paired host can be selected while
   disconnected. Connect it before typing.
2. Open **Bluetooth remote**, put the BLE keyboard into pairing mode, choose
   **Scan for remotes**, select the keyboard and pair it.
3. Under **Key mapping**, choose an activity, then its **BLE keyboard target**.
   Repeat for each activity and choose **Save mappings**. The choices survive restart.
   Choosing **Off** for every target and saving restores normal button mapping.
4. Start an activity, focus a search field and type. The host controls layout and
   key repeat. Release all keys after changing activity or reconnecting. If the
   keyboard disconnected during a hold, tap and release Shift before typing again.

Use a BLE HID keyboard with a stable address and a standard eight-byte report
(modifiers, reserved byte, six key slots, HIDS report ID 0 or 1). The bonded
notification path expects the eight bytes without an ID. Composite devices with
other eight-byte notifications, custom layouts, NKRO, media keys, keyboards requiring
passkey entry, Classic Bluetooth input and USB receivers are outside this mode.
Typing bypasses mapped buttons, key layers and button events for this input.
Only a running activity with a selected, connected keyboard host receives typing.
While a key is held, the Hub ignores other keyboard commands for that host.
The optional Bluetooth packet dump omits ACL data in both directions, including
when forwarding is off, so it cannot capture typing during a settings change.
A busy controller can drop a keystroke. The Hub never queues typing for reconnect.

## Repository Structure

```text
.
├── app/                    # The Harmony-NG app
│   ├── ui/                 # Web app (Svelte 5, TypeScript, Vite): the Hub's default page, at /app/
│   ├── core/, cli/         # Device tools in Rust: the hng-core library and the hng command line
│   ├── hub-account/        # Rust crate shared with the native apps (harmony-ng-apps)
│   ├── plugins/            # Rust crate shared with the native apps (harmony-ng-apps)
│   ├── remotes/            # Rust crate shared with the native apps (harmony-ng-apps)
│   ├── installer/          # Graphical Hub installer (Tauri): the installer app of the release
│   └── mcp/                # hng-mcp: local MCP server for AI agents
├── android-app/            # Legacy web UI (at /index.html) & Android Capacitor project
├── frontend/               # Second web UI (frozen, see ROADMAP phase 5)
├── build/                  # Cross-compilation toolchains, build, and deploy scripts
│   ├── kernel6/            # Linux 6.18 LTS port: Device Tree, drivers, config, scripts
│   │   ├── ar9330_logitech_harmony-hub.dts # Hub Device Tree source
│   │   ├── drivers/        # Own drivers (harmony_cc2544, harmony_i2s, harmony_pimento)
│   │   ├── harmony_hub.config # Linux 6.18 kernel configuration
│   │   ├── init.c          # The kernel image's /init: mounts the root file system, starts rc.sh
│   │   └── rc.sh           # Linux 6.18 PID 1 init and fallback shell script
│   ├── build_kernel6.sh    # Kernel 6.18 MIPS cross-compilation builder
│   ├── build_rootfs6.sh    # SquashFS XZ root filesystem builder
│   ├── build_btstack.sh    # MIPS32 BTstack cross-compilation script
│   ├── build_webui.py      # Builds the web app and the legacy web UI (Vite), gzip compressed
│   ├── compile_all.sh      # Master build script for Hub and remote binaries
│   └── deploy_hub.py       # Hub deployment script (cross-platform Python)
├── CONTRIBUTING.md         # Rules for issues and pull requests
├── docs/                   # Technical documentation
│   ├── API.md              # Complete REST & WebSocket API specification
│   ├── PLUGINS.md          # Plugin architecture, marketplace, and developer guide
│   ├── BLUETOOTH_HID_CODES.md # Bluetooth HID keycodes and mappings
│   ├── REMOTE.md           # Remote hardware, RF protocol, and display specs
│   ├── REMOTE_BATTERY_OPTIMIZATION.md # Power management & battery life guide
│   ├── FIRST_INSTALL_HUB.md # First-time installation and rooting guide for Hub
│   ├── FIRST_INSTALL_REMOTE.md # First-time installation and setup guide for the remote
│   ├── HARMONY_RF_PROTOCOL.md # Reverse-engineered CC2544 2.4GHz RF protocol
│   ├── HOME_ASSISTANT.md   # Home Assistant: API, MQTT, MQTT discovery, Logitech protocol
│   ├── ETHERNET_AND_NETWORK_SETUP.md # Hub Ethernet and network configuration guide
│   ├── RNDIS_AND_NETWORK_SETUP.md # USB network (RNDIS) driver and setup guide
│   ├── openapi.yaml        # OpenAPI 3.1 description of the HTTP API
│   ├── index.html          # Swagger UI page for openapi.yaml (GitHub Pages)
│   ├── OFFLINE_UNBRICK_AND_ROOT_GUIDE.md # Hub recovery: emergency boot, factory reset, serial console
│   ├── ROADMAP.md          # What is done and what is open
│   ├── DEV_BUILDS.md       # Development builds over OTA (nightly, pull requests, branches)
│   ├── APP_RELEASES.md     # Releases of the web app and of hng-core, for the apps built on them
│   ├── UI_DESIGN.md        # Design of the app (web app built; Android and desktop shells open)
│   ├── UI_INVENTORY.md     # Legacy web UI inventory: the parity checklist for roadmap phase 5
│   ├── TEST_COVERAGE.md    # Test coverage map: features, the tests that prove them, gaps
│   ├── PARITY_REPORT.md    # New app parity audit: proof per inventory row, gaps, what needs hardware
│   └── TRANSLATIONS.md     # Web UI languages: keys, checks, machine translations to check
├── drivers/windows/rndis/  # Windows RNDIS driver package for the remote's USB network
├── remote/                 # Remote userspace binaries and deployment tools
│   ├── bootstrap_serial.py # Hardware serial bootstrap
│   ├── deploy_remote.py    # Remote deployment script (cross-platform Python)
│   ├── setup_remote.py     # Multi-step remote provisioning tool
│   └── rcS.local           # Remote boot script (starts USB Ethernet and SSH)
├── scripts/                # Version bump, release notes, OTA publishing, CA bundle update
├── tests/                  # Host test suite (tests/run_mock_suite.sh)
├── payload/
│   ├── bin/                # Target MIPS executables for Hub
│   ├── scripts/            # Hub startup (init.sh), network manager
│   └── source/             # Clean-room native C source code
│       ├── hub_daemon.c    # Hub micro-daemon and master select() loop
│       ├── config_store.c  # Atomic JSON device/activity configuration store
│       ├── http_server.c   # Lightweight REST JSON API server
│       ├── ws_server.c     # RFC 6455 WebSocket server
│       ├── state_watch.c   # Pushes Bluetooth, remote and config changes to web UIs
│       ├── ir_i2s.c        # IR transmitter and receiver on DMA I2S driver (/dev/i2s)
│       ├── ir_encoder.c    # IR keycode encoders: special cases + table of all archive protocols
│       ├── rf_main.c       # hub_rf: CC2544 RF protocol engine (with rf_*.c)
│       ├── hub_btstack/    # BTstack Bluetooth HID daemon integration
│       ├── remote/         # Remote framebuffer GUI & input application (remote_ui)
│       └── hub_util.c      # Multicall utility (sntp, ota-verify, ota-channel, usbwifi, flash-image)
└── tools/
    ├── backup_hub.py       # Golden and rolling tar backups of the Hub's configuration over SSH
    ├── factory_reset.py    # Revert to stock: runs the device's factory_reset.sh
    ├── harmony_firmware.py # SUS firmware check, download, flasher & icon extractor
    ├── harmony_hid.py      # USB HID client for Hub and touchscreen remotes
    ├── hub_discovery.py    # Finds the Hubs on the network: Harmony-NG (mDNS), stock (SSDP)
    ├── install_hub.py      # One-command install: root, stock backup, Linux 6.18, deploy, check
    ├── install_kernel6.py  # Automated transition to Linux 6.18 LTS system
    ├── rollback_kernel6.py # Rollback tool from Linux 6.18 LTS back to stock firmware
    ├── migrate_hub_configs.py # Migrate stock configurations to current devices/activities
    ├── ota_sign.c          # Ed25519 key and signature tool for OTA manifests
    ├── remote_render/      # Draws remote screens on a PC with firmware code (PNG)
    ├── remote_simulator/   # Runs the remote firmware's screens on a PC, in a browser or over MCP (see docs/FIRMWARE_UI_ITERATION_LOOP.md)
    ├── restore_stock.py    # All-in-one stock restore and configuration recovery tool
    ├── rf_debug/           # rf_query and rf_sniff: CC2544 radio debug tools
    ├── root_hub_usb.py     # USB HID root unlock tool with auto stock backup (.tar)
    ├── set_wifi_usb.py     # Read or set Hub Wi-Fi over USB when it is on no network
    ├── setup_remote_driver.ps1 # Windows: RNDIS driver and static IP for remote USB network
    ├── ssh_hostkeys.py     # SSH host key policy shared by host tools (--reset-host-key)
    ├── unbrick_recovery/   # Tools to get Dropbear back onto Hub without SSH
    └── usb_state.py        # USB device state, Windows driver and IP checks
```

---

## Building from Source

Building requires Linux (or WSL2) and the Bootlin toolchains below, extracted into `build/toolchains/`. The build scripts take only the folder of the version they are set to (`TOOLCHAIN_VER`, default `2026.08-1`; `2017.05` extracts to the unversioned `mips32--uclibc--stable`) and stop when it is missing: no other folder and no glibc compiler is used instead. CI and the release use exactly these files and check them:

| Toolchain | File ([toolchains.bootlin.com](https://toolchains.bootlin.com/): architecture, uclibc, stable) | SHA-256 |
|---|---|---|
| Hub, MIPS32 big-endian | `mips32--uclibc--stable-2026.08-1.tar.xz` | `bc4529aec62251d2dc59215944354b571dd8a66c4cfb17a552663f50a6d9e290` |
| Remote, ARMv5 EABI | `armv5-eabi--uclibc--stable-2026.08-1.tar.xz` | `2e78440c4b37a9c84d6165f12fd2525e72bf88c32445e1c3400d1e01384c92ce` |
| Rescue `hub_util` (stock 2.6.31 Hubs), MIPS32 | `mips32--uclibc--stable-2017.05-toolchains-1-1.tar.bz2` | `a75aeb0f82eaeaf1989a7dfdf80219486b5ed1470c29c6f253fbcf824922c29f` |

Both are Bootlin 2026.08-1 with gcc 15.3.0, Linux 5.10.269 headers, and uClibc-ng 1.0.59 (with 64-bit `time_t`). Hub binaries link dynamically against the Linux 6.18 rootfs's shared `uClibc-ng 1.0.59`, and so do the remote's root file system (BusyBox, dropbear: `LINK=shared build/build_busybox.sh arm`, `build/build_minimal_dropbear.sh arm`, then `build/build_rootfs6_remote.sh`) and the shared-library `remote_ui` of the RF update; the static `remote_ui` stays for remotes without that library (with `hub_util` linked statically so pre-reboot OTA works on older `1.0.24` rootfs images). For static tools targeting stock Linux 2.6.31 Hubs (`TOOLCHAIN_VER=2017.05`), the legacy Bootlin 2017.05 MIPS toolchain of the table is used. `build/compile_all.sh` writes the platform of what it built (`build/output/platform`, `v4-time64` for uClibc-ng 1.0.59) from the toolchain's C library; the publish scripts put it in the signed manifest, where every Hub of the other platform refuses it. The binaries kept in the repository (SSH servers) are listed in `tools/bin/README.md`.

The Linux 6.18 kernel and root file system also need on the build host: `mips-linux-gnu-gcc` (gcc-mips-linux-gnu), flex, bison, bc, xz, `mkimage` (u-boot-tools), `mksquashfs` (squashfs-tools) and `depmod` (kmod; `HOST_DEPMOD=` names one that is not at `/sbin/depmod`), plus the kernel tarball at `~/kbuild6/linux-6.18.65.tar.xz` (or `KERNEL_TARBALL=`), which `build_kernel6.sh` does not download. Build in this order (the one of `build/ci_build_all.sh`):

```bash
# 1. Remote binaries (ARM): remote_ui, remote_sync, the themes and remote_ui.ota.gz, plus the
#    shared-library builds (remote/bin/shared) and remote_ui-shared.ota.gz, which the Hub sends to
#    remotes whose Linux 6.18 root file system has the C library
./build/compile_all.sh remote

# 2. Hub binaries (MIPS32 big-endian): hub_util, hub_daemon, hub_fetch, hub_rf and hub_btstack.
#    "hub" instead of "all" leaves out hub_btstack, and the deploy then installs no Bluetooth daemon.
#    hub_btstack fetches the pinned BTstack commit with git (network needed once).
./build/compile_all.sh all

# 3. The static hub_util that tools/install_kernel6.py needs (it runs on the stock 2.6.31 kernel
#    too: the 2017.05 toolchain, 32-bit time)
LINK=static TOOLCHAIN_VER=2017.05 ./build/compile_all.sh util

# 4. The parts of the root file system, then the kernel and the root file system images
./build/build_busybox.sh mips && ./build/build_minimal_dropbear.sh && bash build/build_wpa_supplicant.sh
bash build/build_bluez_tools.sh && bash build/build_e2fsprogs.sh
bash build/build_kernel6.sh && bash build/build_rootfs6.sh

# 5. The web app (app/ui, served at /app/, the Hub's default page) into payload/www/app and the
#    legacy web UI (android-app/, served at /index.html) into payload/www, gzipped as the Hub
#    serves them. The packages are installed when missing (npm ci; the web app needs
#    Node ^22.22.2, ^24.15.0 or >=26). --app-only builds just the web app
python3 build/build_webui.py
```

`./build/compile_all.sh host` builds hub_daemon, hub_fetch (with `lib/libbearssl.so.0`) and hub_btstack
for a Linux host with glibc instead of a Hub, with the host `gcc` or the compiler in `CC` (e.g.
`CC=aarch64-linux-gnu-gcc`), into `build/output/host`; no MIPS toolchain is needed and `payload/` is
left alone. It is the base for projects that run the firmware on other hardware: they give their own IR
backend (`IR_SRC`), output folder (`HOST_OUT`) and compiler flags (`EXTRA_CFLAGS`).

The host tools (`build/deploy_hub.py`, `remote/setup_remote.py`, `remote/deploy_remote.py` and the Python tools in `tools/`) need Python 3.13 or newer and stop with a message on an older one.

Deploy to Hub over SSH:
```bash
python build/deploy_hub.py <HUB_IP>
```
Options: `--ui legacy|new` (the web UI at `/index.html`: `android-app/`, the default, or `frontend/`; the web app at `/app/` is built and deployed with either; when its build fails, the deploy goes on without it and removes the Hub's `/app/`, so the Hub opens the legacy web UI), `--webui-only`, `--reboot` (default is a hot restart), `--dry-run` / `-n` (reports what would change), `--no-backup`, `--stage-remote-ota`, `--dev-btstack` (installs `build/output/hub_btstack_dev`, the Bluetooth daemon with BTstack info logs; from a git checkout only), `--key <private key>`, `--user` and `--skip-kernel-check`.

`deploy_hub.py` does not deploy to a Hub on the stock kernel: it offers to run `tools/install_kernel6.py` first. It compares the Hub's kernel and root file system with the local images (`--skip-kernel-check` skips that).

### Running the tests

```bash
python -m pip install pyyaml aioharmony==1.0.8
bash tests/run_mock_suite.sh  # firmware tests
./tests/run_host_tools.sh     # host tools tests
```

For changes to C code, CI also runs the C tests under sanitizers and a static analysis; [`tests/suite.d/README.md`](tests/suite.d/README.md#sanitizers-and-static-analysis) says how to run them locally.

CI runs both test suites on Python 3.13 against mock hardware; neither needs a Hub or a remote.

The web app and the legacy web UI come in eight languages; see [`docs/TRANSLATIONS.md`](docs/TRANSLATIONS.md) for how texts are translated and how to check them.

---

## Extracting Official Remote UI Icons

The official Logitech Elite remote firmware contains about 1,350 official UI icons (activity icons, command glyphs, power toggles, device branding). You can extract all stock icons directly from the official firmware bundle (`.hfw2` SquashFS filesystem) without needing a remote connected over USB or transferring files over SSH.

### Automated Extraction During Hub Deployment
The Hub no longer keeps Logitech's icon archive (about 2 MB of flash, from a Logitech server that may go away). After an update it keeps the stock icons your devices, activities and favorites use as single files in `/data/harmony/stock_icons` and removes the archive. New icons come from the online icon catalog: in the app, pick one in the icon picker's Online tab, or use "Icons from the catalog" on the Devices or Activities screen, which finds a picture for each item without one; the app uploads it to the Hub, and the Hub sends it to the remotes.

`python build/deploy_hub.py <HUB_IP>` builds and uploads `build/icons.tar.gz` only when the Hub needs it once (a stock configuration whose icons are not kept yet), then the Hub trims it as above. `--icon-archive` uploads the full archive and keeps it on the Hub (Settings → Custom icons → "Keep the archive" in the app does the same for an archive still there). `--no-icons` skips the question and the build (for a script, which has no one to answer it).

### Standalone Extraction Using Python
You can also extract icons or build the Hub's icon archive manually at any time on any platform (Windows, macOS, Linux). 7-Zip must be installed (`7z` or `7zz` on the PATH: 7-Zip on Windows, p7zip on Linux, `brew install sevenzip` on macOS); the tool stops with an error without it:

```bash
# Extract all official icons and build the Hub's icon archive:
python tools/harmony_firmware.py extract-icons --archive build/icons.tar.gz

# Or extract raw PNG icons into a directory of your choice:
python tools/harmony_firmware.py extract-icons --out-dir data/remote_icons/extracted

# Use a firmware bundle you already have instead of downloading one:
python tools/harmony_firmware.py extract-icons --firmware path/to/remote.hfw2 --archive build/icons.tar.gz
```
Without `--firmware` the tool uses the newest remote `.hfw2` bundle in `firmware/` and downloads one only when there is none. `--android` also copies the PNGs into `android-app/public/assets/icons/`.

---

## Backup & Restoration Safety (No Gzip)

All Hub configuration backups and stock configuration restores (`tools/root_hub_usb.py`, `tools/restore_stock.py`, `tools/backup_hub.py`) use **plain uncompressed tar archives** (`.tar`, not `.tar.gz`).

The Hub can also keep encrypted copies of its configuration in a secret GitHub gist, daily or weekly and on demand: see [Encrypted backups to GitHub](docs/GIST_BACKUP.md).

The switch to Linux 6.18 (`tools/install_kernel6.py`) saves the flash partitions as raw images in `backups/<hub>-<date>/` (`kernel.bin`, `kernel2.bin`, `root.bin`, `mfg.bin`, `data.bin`, `cache.bin`). Keep that folder: `rollback_kernel6.py` needs it, and it is the only way back to stock.

- **Why no gzip?** Embedded MIPS BusyBox has limited RAM and flash bandwidth. Streaming uncompressed tar avoids CPU exhaustion, reduces write cycles, and prevents out-of-memory kernel panics during recovery.
- **Stock Backup Location**: `backups/stock_hub_backup_<timestamp>.tar` (and `backups/stock_hub_backup_latest.tar`).
- **Restoration**: `python tools/restore_stock.py` restores `/cache` and `/data` cleanly and reboots into configured stock firmware. To roll back a Linux 6.18 Hub to stock, use `python tools/rollback_kernel6.py <YOUR_HUB_IP> backups/<hub>-<date>`.

---

## API Documentation & OpenAPI Specification

Harmony-NG exposes an extensive local REST and WebSocket API running on port `8089`.

- **Interactive Swagger UI (GitHub Pages)**: [https://harmony-ng.github.io/harmony-ng/](https://harmony-ng.github.io/harmony-ng/)
  - Features real-time **"Try it out"** testing against your local Harmony Hub (e.g. `http://<hub-ip>:8089` or `http://harmony-ng-<hub_id>.local:8089`).
- **OpenAPI 3.1 Spec**: [`docs/openapi.yaml`](docs/openapi.yaml)
- **HTTP & WebSocket API Specification**: [`docs/API.md`](docs/API.md)
- **Home Assistant Integration Guide**: [`docs/HOME_ASSISTANT.md`](docs/HOME_ASSISTANT.md)
- **Development builds over OTA (nightly, pull requests, branches)**: [`docs/DEV_BUILDS.md`](docs/DEV_BUILDS.md)
- **Release tests on hardware (checklist and report form for testers)**: [`docs/RELEASE_TESTS.md`](docs/RELEASE_TESTS.md)
- **Releases of the web app and of `hng-core`, for apps built on them**: [`docs/APP_RELEASES.md`](docs/APP_RELEASES.md)
- **Plugin Architecture & Developer Guide**: [`docs/PLUGINS.md`](docs/PLUGINS.md)
- **Ethernet & Network Setup Guide**: [`docs/ETHERNET_AND_NETWORK_SETUP.md`](docs/ETHERNET_AND_NETWORK_SETUP.md)
- **Hub logs and log levels (set in the web app under Settings, System, or with `POST /system`)**: [`docs/API.md`, section 1.7](docs/API.md#17-hub-logs)

---

## Contributing

Issues and pull requests are welcome. Read [`CONTRIBUTING.md`](CONTRIBUTING.md) before you open a pull request.

---

## Organization & Maintainers

Harmony-NG is created by [@iranl](https://github.com/iranl) and maintained under the [Harmony-NG](https://github.com/Harmony-NG) GitHub organization.

- **Creator**: [@iranl](https://github.com/iranl)
- **Organization Admins**: [@iranl](https://github.com/iranl), [@alexdelprete](https://github.com/alexdelprete)

| Repository | Scope | Maintainers |
|---|---|---|
| [`Harmony-NG/harmony-ng`](https://github.com/Harmony-NG/harmony-ng) | Hub & remote firmware (`C`, Linux 6.18) | [@iranl](https://github.com/iranl), [@alexdelprete](https://github.com/alexdelprete) |
| [`Harmony-NG/harmony-ng`](https://github.com/Harmony-NG/harmony-ng) | Install & device tools (`hng-core`, `hng`, Rust) | [@alexdelprete](https://github.com/alexdelprete), [@Triskae](https://github.com/Triskae), [@iranl](https://github.com/iranl) |
| [`Harmony-NG/harmony-ng`](https://github.com/Harmony-NG/harmony-ng) | Hub WebUI (`app/ui`, Svelte 5) | [@Triskae](https://github.com/Triskae), [@iranl](https://github.com/iranl), [@alexdelprete](https://github.com/alexdelprete) |
| [`Harmony-NG/harmony-ng-plugins`](https://github.com/Harmony-NG/harmony-ng-plugins) | Community plugins & device templates | [@iranl](https://github.com/iranl) |
| [`Harmony-NG/ha-harmony-ng`](https://github.com/Harmony-NG/ha-harmony-ng) | Home Assistant integration (Python) | [@alexdelprete](https://github.com/alexdelprete) |
| [`Harmony-NG/harmony-ng-tauri`](https://github.com/Harmony-NG/harmony-ng-tauri) | App for Android, Windows, Linux & macOS (Svelte 5 + Tauri 2) | [@alexdelprete](https://github.com/alexdelprete), [@iranl](https://github.com/iranl), [@Triskae](https://github.com/Triskae) |
| [`Harmony-NG/harmony-ng-apps`](https://github.com/Harmony-NG/harmony-ng-apps) | Client apps for Apple platforms, desktop, Android & Pebble (GPUI / SwiftUI) | [@avias8](https://github.com/avias8), [@Triskae](https://github.com/Triskae) |

---

## License & Legal Information

This project is licensed under the **MIT License**. See [`LICENSE`](LICENSE) for complete terms.

### Attribution & Acknowledgments
This project was originally inspired by and based on the foundational research and repository created by [Ripthulhu](https://github.com/Ripthulhu) (`harmony-hub-control` and `harmony-hub-root`). We express our sincere gratitude and credit to **Ripthulhu** for the original idea, pioneering hardware investigations, and proof-of-concept groundwork before this complete architectural reimplementation and expanded feature suite was undertaken. Both repositories are licensed under the [BSD Zero Clause License](https://github.com/Ripthulhu/harmony-hub-control/blob/main/LICENSE) (0BSD): `harmony-hub-control` © 2026 Ripthulhu and Mathijs Roosen, `harmony-hub-root` © 2026 Ripthulhu.

- **Design based on Melodious**, [github.com/schlambos/harmony-hub-control](https://github.com/schlambos/harmony-hub-control): the app's design ([`docs/UI_DESIGN.md`](docs/UI_DESIGN.md)) follows the Melodious design system by Matthew Gibbons (MIT License).
- The Harmony-NG icon and logo are by [alexdelprete](https://github.com/alexdelprete), from [ha-harmony-ng](https://github.com/Harmony-NG/ha-harmony-ng/tree/main/custom_components/harmony_ng/brand) (MIT License).

### Third-Party Components
- **Ripthulhu's harmony-hub-control and harmony-hub-root**: BSD Zero Clause License (0BSD).
- **BlueKitchen BTstack**: Dual-licensed; free for non-commercial open-source use.
- **cJSON**: MIT License (Dave Gamble and contributors).
- **stb libraries**: MIT / Public Domain (Sean Barrett).
- **Dropbear**: MIT/X11-style license (Matt Johnston).
- **BearSSL**: MIT License (Thomas Pornin).
- **uClibc-ng**: LGPL-2.1.
- **wpa_supplicant**: BSD license (Jouni Malinen and contributors), built with wolfSSL (GPL-2.0) and OpenWrt's libnl-tiny (LGPL-2.1).
- **wireless-regdb**: ISC license (the regulatory database in the root file system).
- **linux-firmware**: the USB Wi-Fi adapters' firmware files, each under its own redistribution licence (see the `WHENCE` file of linux-firmware).
- **GPL-2.0 parts in the release**: the Linux kernel and the four own drivers (`build/kernel6/drivers`), U-Boot (U-Boot-NG, GPL-2.0+), BusyBox, the BlueZ tools and `mke2fs` (e2fsprogs). Where their sources are: [`build/vendor/README.md`](build/vendor/README.md) and the build scripts in `build/`.

### Trademark Disclaimer
Logitech, Harmony, and associated trademarks are the property of Logitech Europe S.A.
This project is an independent community development effort to keep working hardware out of landfills and is not affiliated with, endorsed by, or sponsored by Logitech.
