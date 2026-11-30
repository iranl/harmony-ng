# Harmony-NG

Independent, open-source local control firmware and companion suite for the **Logitech Harmony Hub**, the **Harmony touchscreen remotes** (Elite, Ultimate, Ultimate One, Ultimate Home, 950, Touch), **Harmony Companion**, and **Harmony Smart Control** remotes. Restores full universal remote and smart home functionality with zero cloud dependency after Logitech's end-of-life (EOL).

Harmony-NG 4.0.0 brings a **custom modern Linux 6.18 LTS kernel**, upstream wireless with **WPA3-Personal (SAE)**, **USB Wi-Fi 5 (5 GHz)** support, native in-tree USB Ethernet, major RAM/CPU reductions, and complete local feature parity via community plugins and Home Assistant MQTT integration.

<div align="center">
  <table>
    <tr>
      <td width="65%" align="center">
        <b>Harmony Hub Web UI & Companion App</b><br>
        <i>Autonomous local control console (REST & WebSockets)</i><br><br>
        <img src="docs/images/hub_webui.png" alt="Harmony Hub Web UI" width="100%">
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

Setting up Harmony-NG takes just a few minutes. Pre-built release bundles containing all binaries, kernel images, scripts, and deployment tools are ready on the [**Releases Page**](https://github.com/iranl/harmony-ng/releases) — **no compilation required**.

| Target | Installation Guide | Requirements |
| :--- | :--- | :--- |
| **Harmony Hub** | [**Harmony Hub Installation Guide**](docs/FIRST_INSTALL_HUB.md) | Harmony Hub (Standard `046D:C129` or Pro 2400 `046D:C132`), Micro-USB cable, PC (Windows, macOS, or Linux) with Python 3.13 or newer |
| **Harmony Touchscreen Remotes** | [**Harmony Remote Installation Guide**](docs/FIRST_INSTALL_REMOTE.md) | Harmony Elite, 950, Ultimate or Pro 2400 Remote (Skin 116), Micro-USB cable, PC with Python 3.13 or newer *(tested on a Harmony Ultimate, 2013; Ultimate Home, Touch and Pro 2400 supported)* |
| **Harmony Companion & Smart Control** | [**RF Remotes Guide**](docs/REMOTE.md#harmony-companion--smart-control-screenless-remotes) | Harmony Companion or Smart Control remote; pairs directly over 2.4 GHz RF (no USB connection or rooting needed) |
| **Android Companion App** | [Download APK from Releases](https://github.com/iranl/harmony-ng/releases) | Android phone or tablet (Android 6 or newer); token-authenticated connection ([details](docs/FIRST_INSTALL_HUB.md#5-accessing-the-web-console--android-app)) |
| **Web UI** | Pre-installed on Hub at `http://<hub-ip>:8089` | Modern web browser |
| **Ethernet Setup** | [**Ethernet & Network Guide**](docs/ETHERNET_AND_NETWORK_SETUP.md) | Native onboard RJ45/PoE (Pro 2400) or OTG Micro-USB Ethernet Adapter (Standard Hub) |
| **Plugins & Marketplace** | [**Plugin Architecture & Guide**](docs/PLUGINS.md) | Community drivers (Roku ECP, PS5 Wake, Android TV) via 1-click marketplace |

### 3-Step Hub Setup Workflow

1. **Step 1: Root Hub over USB HID** (Stock Hub only):
   Connect the Hub to your PC via Micro-USB and run the automated root tool:
   ```bash
   python tools/root_hub_usb.py --wifi-ssid "YourNetworkName"   # asks for Wi-Fi password
   # Or if already connected to your network:
   python tools/root_hub_usb.py --hub-ip <YOUR_HUB_IP>
   ```
   This verifies official firmware, backs up stock partitions to `backups/`, installs Dropbear SSH with an Ed25519 key, and enables permanent key-only SSH access.

2. **Step 2: Transition to Linux 6.18 LTS System**:
   Run the automated kernel 6 installer from your PC:
   ```bash
   python tools/install_kernel6.py <YOUR_HUB_IP>
   ```
   The installer backs up all stock partitions, stages the compressed SquashFS rootfs, writes the Linux 6.18 LTS kernel, merges the data and cache partitions into a unified 10 MB storage partition, restarts into the modern kernel, and deploys Harmony-NG 4.0.0. *(Hubs already running Harmony-NG 3.x also upgrade with this single command).*

3. **Step 3: Access Web Console**:
   Open `http://<YOUR_HUB_IP>:8089` in your browser. Complete setup, pair remotes or Bluetooth devices, and configure activities. Subsequent updates install with one click over the air (OTA) directly from the Web UI.

> [!IMPORTANT]
> **Authentication is off after install**: every device on your network is admin on the Hub until you turn it on (web UI, **System** page, **User Accounts & Access Control**). See [API.md, section 11](docs/API.md#11-authentication--security-architecture).

---

## Architecture Overview

```
                      +-----------------------------------+
                      |   Client Application (SPA / App)  |
                      |  - Modern Vite + Vanilla JS + CSS |
                      |  - Android Capacitor Companion    |
                      +-----------------+-----------------+
                                        | HTTP REST & WebSockets
                                        v
+---------------------------------------+---------------------------------------+
|  Harmony Hub (Atheros AR9330 SoC - MIPS32 Linux 6.18 LTS)                     |
|                                                                               |
|  [Base OS & Kernel 6.18]                                                      |
|   ├── Upstream Device Tree (ar9330_logitech_harmony-hub.dts) + Ramoops        |
|   ├── Clean-room in-tree drivers: harmony_cc2544, harmony_i2s, harmony_pimento|
|   ├── Native Device Tree EHCI USB 2.0 Host (480 Mbps) + In-Tree Ethernet     |
|   ├── Upstream mac80211 + wpa_supplicant 2.11 (WPA3-SAE & USB Wi-Fi 5)       |
|   ├── SquashFS XZ rootfs + JFFS2 writable overlay (unified 10MB partition)    |
|   └── Kernel futex support (zero CPU spinning in pthread cond_timedwait)      |
|                                                                               |
|  [hub_daemon] (Lean Native C Micro-Daemon & Master select() Loop)             |
|   ├── Consolidated supervisor loop in init.sh (CPU < 2%, RAM < 8MB)           |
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
| **Cloud Dependency** | **100% Mandatory**: Requires Logitech AWS cloud servers for account authentication, provisioning, configuration sync, and unbricking. Bricked once servers go offline. | **0% Zero Cloud**: Fully autonomous local operation. No external servers, telemetry, or account sign-in required. Runs permanently offline. |
| **Kernel & Base OS** | **End-of-Life Linux 2.6.31 (2011)**: Ancient vendor kernel without Device Tree, monolithic Lua 5.1 runtime consuming 12–16 MB RAM and 15–30% CPU, guarded by aggressive watchdog (`/usr/bin/watchdog`). | **Modern Linux 6.18 LTS Kernel**: Custom AR9330 port with upstream Device Tree, kernel futexes, SquashFS XZ rootfs + writable overlay, single ~10 MB storage partition, and unified daemon supervisor loop in `init.sh` (< 2% CPU, < 8 MB RAM). |
| **Web & App Interface** | **Cloud-Mediated Mobile App**: iOS/Android app routes all initial discovery and setups through remote AWS endpoints. Local WebUI was completely removed in v4.x. | **Integrated Local WebUI & Android App**: Fast SPA served directly from Hub flash (gzip-compressed), with companion Capacitor Android app and live WebSocket streaming. Optional login with user accounts (admin/operator roles) and API tokens. |
| **Networking & Wi-Fi** | **Wi-Fi 2.4 GHz Only (WPA2)**: Restricted to 802.11b/g/n wireless. Micro-USB port locked to device gadget mode (USB serial / HID). No Ethernet support. | **Dual Network (Wi-Fi + Ethernet) & WPA3**: WPA3-Personal (SAE) + WPA2 via upstream mac80211 and `wpa_supplicant 2.11`. Supports optional **USB Wi-Fi 5 (802.11ac / 5 GHz)** dual-band adapters with smart failover. Native Ethernet on Pro 2400 (onboard Atheros GMAC `eth1` with PoE) and Standard Hub (native Device Tree EHCI USB host mode). Seamless link-state failover and unified static IP handover. See [Ethernet & Network Setup Guide](docs/ETHERNET_AND_NETWORK_SETUP.md). |
| **Ethernet Subsystem** | **Zero / Unsupported**: No Ethernet hardware on standard Hub; Pro 2400 locked to factory network configuration. | **Native In-Tree USB Host & Ethernet**: High-Speed (480 Mbps) USB 2.0 host controller probed natively via Device Tree on Linux 6.18 (retiring legacy `/dev/mem` `register_ehci` hacks). Native in-tree kernel drivers (Realtek RTL8152/8153, ASIX, CDC-Ethernet) compute big-endian checksums correctly without requiring `eth_fix`. |
| **IR Transmission** | **HAL Subsystem**: Closed-source `hal` binary driving proprietary I2S kernel driver, restricted to fixed cloud database code sets. | **Own Clean-Room I2S IR Engine**: Custom kernel driver (`harmony_i2s.c`) and userspace engine (`ir_i2s.c` / `ir_encoder.c`). Supports raw Pronto hex, Harmony raw timings, NEC family, Sony, RC5, RC5x, Sharp, Samsung, Toshiba, GoVideo, Roku, Saitek, Cambridge, and Sky 28 Bit keycodes across Port 1, Port 2, or front blaster. Hardware learning receiver with one-shot and continuous capture modes. |
| **Bluetooth Engine** | **BlueZ 4 Stack**: Legacy BlueZ daemon with heavy D-Bus overhead, prone to random disconnections and pairing drops. | **BlueKitchen BTstack**: Exclusive `HCI_CHANNEL_USER` socket access, console loglevel 1 BCSP UART isolation (eliminating kernel printk noise on CSR8811 UART), persistent pairing table, media keys, and automatic reconnect scripts. |
| **RF Remote Engine** | **Proprietary eQuad Protocol**: Managed by `hal_hub` via `/dev/rfspi`. Locked to stock remote pairings and cloud IDs. | **Clean-Room CC2544 Driver**: Direct `/dev/rfspi` SPI Report `0x12` & `0x20` framing with ACK tracking, dynamic pairing, instantaneous bidirectional synchronization across **6 remote slots** (touchscreen remotes, Companion, Smart Control), with MQTT event mirroring. |
| **Activity Orchestration** | **Rigid Cloud Sequences**: Static power macros compiled in the cloud. Out-of-sync devices require stepping through mobile "Fix It" wizards. | **Stateful C Orchestrator**: `orchestrator.c` builds each switch from the leaving and entering activities, manages device interlocks, step queues, power delays, hold actions, and emits live WebSocket and MQTT progress feeds. |
| **Smart Home & Automation** | **Cloud Skill & Deprecated XMPP**: Local XMPP blocked in firmware v4.15.206. Cloud skills face deprecation. | **Native Bidirectional MQTT**: Built-in MQTT client with Home Assistant MQTT Auto-Discovery (activity `select`, `sensor`, and `button` entities). Full REST & WebSocket API, mDNS discovery (`_harmony-ng._tcp`), and an optional Logitech protocol layer (port 8088 with SSDP). |
| **Security & Toolchain** | **Vulnerable Legacy Libraries**: Outdated uClibc 0.9.x with unpatched security flaws (CVE-2021-43523, CVE-2022-30295), statically duplicated across binaries. | **Modern uClibc-ng / musl Toolchain**: Security-hardened C library, shared rootfs libraries saving RAM and flash, modern BusyBox applets in `/cache/bin`, pruned `hub_util`, and Ed25519-signed OTA updates with multi-channel support (Stable, Beta, Nightly, PR test builds). |
| **Storage & USB Offload** | **Flash Wear & 16 MB Exhaustion**: Split 5MB `/data` and 5MB `/cache` partitions prone to exhaustion. Unmonitored writes to JFFS2 flash. | **Unified Partition & USB Storage Offload**: Single merged ~10 MB storage partition. Runtime logs/PIDs in tmpfs. Plug in any USB flash drive to offload remote icons and community plugins to `/mnt/usb`, preserving internal flash. |
| **Extensibility & Plugins** | **Zero / Closed**: No plugin or custom driver support. Restricted to stock cloud code sets. | **Plugin System & 1-Click Marketplace**: Supervised community micro-daemons (Roku ECP, PS5 Wake, Android TV) run directly on the Hub with zero flash wear (UNIX domain socket IPC), sub-millisecond execution, and custom catalog support. See [Plugin Guide](docs/PLUGINS.md). |

### Harmony Touchscreen Remotes

| Dimension | Stock Logitech Firmware | Harmony-NG Custom Firmware |
| :--- | :--- | :--- |
| **GUI & Display Engine** | **Monolithic Lua GUI**: `luadraws` + `luaworks` taking 30+ seconds to boot, heavy memory footprint, closed stock assets. | **Native Framebuffer GUI**: `remote_ui.c` rendering directly to `/dev/fb0` (240x320 16-bit RGB565) in under 2 seconds. Anti-aliased bitmap fonts (built in, or per theme as `.faa` files converted from TTF on the build host) and selectable themes. |
| **Touch & Physical Controls** | **Vendor Input Handlers**: Custom event pipes dependent on stock daemons. | **Direct Linux Input Multiplexing**: Linux `/dev/input/event0` (physical buttons), `/dev/input/event1` (motion sensor) and `/dev/input/event2` (touch digitizer), with hold events sent while a key stays down. |
| **Hub Synchronization** | **Desktop USB Sync Required**: Updating button maps or activities required connecting the remote via USB to a PC running MyHarmony. | **Over-the-Air RF Sync**: Over-the-air synchronization over 2.4 GHz CC2544 RF using Report `0x20` protocol. Screen updates state immediately when an activity starts on WebUI or HA. |
| **Battery Life & Power Management** | **High Drain**: Accelerometer polled continuously at 50 Hz, unconfigurable button backlight draining battery in ~24–48 hours. | **Multi-Tier Power Optimization**: LIS3DH accelerometer on its stock motion interrupt (powered down when tilt wake is off), night-mode button backlight scheduler, and configurable screen timeouts. |
| **Offline Autonomy** | **Hub-Dependent Lockout**: Shows a persistent spinning gear / connection error screen if Hub is out of range or offline. | **Autonomous Cached Operation**: Operates smoothly offline from cached device profiles and button maps, with on-screen diagnostic settings and pairing tools. |

---

## 🌟 Key Architectural Innovations in Harmony-NG 4.0.0

### 1. Custom Modern Kernel (Linux 6.18 LTS)
Harmony-NG 4.0.0 completely replaces the 15-year-old vendor Linux 2.6.31 kernel with a clean, custom port of **Linux 6.18 LTS** tailored for the Atheros AR9330 (MIPS 24Kc big-endian):
- **Upstream Device Tree**: Board hardware described cleanly in `build/kernel6/ar9330_logitech_harmony-hub.dts`, including memory ranges, GPIOs, SPI chip-selects, UARTs, and ramoops persistent panic logging.
- **In-Tree Clean-Room Drivers**:
  - `harmony_cc2544.c`: Dedicated SPI driver for the Texas Instruments CC2544 2.4 GHz RF transceiver, implementing Report `0x12` and Report `0x20` protocol framing with hardware interrupt handling.
  - `harmony_i2s.c`: DMA-driven I2S infrared transmitter and receiver replacing the proprietary vendor `ath_i2s`.
  - `harmony_pimento.c`: Front-panel multi-color LED and pairing button handler.
- **Flash Repartitioning & SquashFS Overlay**: Merges the legacy split 5MB `/data` and 5MB `/cache` partitions into a unified **~10 MB JFFS2 writable partition**, mounted as an overlay on top of an XZ-compressed SquashFS root filesystem.
- **Kernel Futex Support**: True kernel-level fast userspace mutexes (`futex`), enabling zero-CPU condition waits (`cond_timedwait`) and thread synchronization without busy-polling.
- **Aggressive RAM Tuning (PR 335)**: Consolidated daemon supervisor loop in `payload/scripts/init.sh` (saving ~1.2 MB RAM across daemons), kernel printk ring buffer sized to 32 KB (`CONFIG_LOG_BUF_SHIFT=15`), tuned VM cache pressure (`vm.page-cluster=0`, `vm.vfs_cache_pressure=150`), and optimized socket buffers.

### 2. Modern Wireless Stack, WPA3 & USB Wi-Fi 5
- **Upstream mac80211 & wpa_supplicant 2.11**: Replaces ancient vendor wireless drivers with modern upstream mac80211 cipher acceleration and `nl80211` driver interfaces.
- **WPA3-Personal (SAE) Support**: Connects securely to modern WPA3-Personal networks as well as mixed WPA2/WPA3 networks.
- **USB Wi-Fi 5 (802.11ac / 5 GHz) Support**: Plug in a compatible USB Wi-Fi 5 adapter at boot (`USB_WIFI_ADAPTER=1` in `/data/harmony/ethernet.conf`), and the Hub automatically operates on high-speed 5 GHz Wi-Fi bands.
- **Smart Wi-Fi Handover & Fallbacks**: Configured with a prioritized fallback network list. If an external USB Wi-Fi adapter is unplugged or goes out of range, the network manager automatically hands over to the built-in 2.4 GHz ath9k radio without interruption.
- **Offline Wi-Fi Setup over USB**: If the Hub is moved to a new network and cannot connect, plug it into any computer over USB and configure Wi-Fi credentials directly using `python tools/set_wifi_usb.py --ssid "YourSSID"`.

### 3. Native Ethernet & Device Tree USB EHCI
- **Native Device Tree USB EHCI Host Controller**: In Linux 6.18, USB 2.0 High-Speed (480 Mbps) host mode is probed natively via Device Tree. This completely retires the legacy Linux 2.6.31 runtime `/dev/mem` syscall table patch (`register_ehci`).
- **Native In-Tree USB Ethernet Drivers**: Modern upstream kernel drivers (Realtek RTL8152/8153, ASIX AX88772/AX88179, CDC-Ethernet) compile in-tree with correct MIPS big-endian checksum calculations. This completely retires the legacy `eth_fix` ioctl tool and eliminates all out-of-tree binary `.ko` modules.
- **Hardware Link Failover**: When Ethernet is plugged in, default routes and subnet traffic switch immediately to the wired link (`eth1` on Pro 2400; `eth2` on Standard Hub). If unplugged, the network subsystem seamlessly falls back to Wi-Fi (`ath0`).
- **Unified Static IP Handover**: With static IP configuration, Ethernet and Wi-Fi share the identical IP address. Immediate Gratuitous ARP announcement (`arping -U -A`) ensures zero dropped TCP sessions or Home Assistant disconnections during cable pull.

### 4. Toolchain Modernization & `hub_util` Pruning
- **uClibc-ng & musl Toolchains**: Built using modern cross-compilers with all upstream security patches applied, resolving historical DNS resolver vulnerabilities (CVE-2021-43523 and CVE-2022-30295).
- **Shared C Runtime**: Binaries on the SquashFS rootfs share runtime libraries, reducing flash footprint and memory bloat.
- **Modern Extended BusyBox**: Comprehensive BusyBox applet suite installed directly to `/cache/bin`.
- **Streamlined `hub_util`**: Pruned obsolete subcommands (`register_ehci`, `eth_fix`, `sync`, `mknod`) in favor of native kernel facilities and standard BusyBox applets.

### 5. Multi-Remote Management (6 RF Slots)
- Uniform support for up to **6 physical remote slots**:
  - Touchscreen remotes (Elite, 950, Pro 2400, Ultimate family)
  - Screenless RF remotes (Companion, Smart Control)
  - Physical Bluetooth BLE remotes (e.g. Homatics B25)
- Independent per-slot configuration maps (`/data/harmony/remote_slot<N>_map.json`), one-click mapping duplication, and dedicated per-slot MQTT button event topics.

### 6. USB Storage Offload
- Connect an external USB flash drive via OTG cable to automatically offload remote UI icon packs and community plugin runtime directories to `/mnt/usb`.
- Prevents flash wear on internal NOR flash and provides virtually unlimited space for custom icons, theme assets, and plugin data.

---

## 🔌 Full Feature Parity & Local Extensibility (Plugins & Smart Home)

Stock Logitech firmware relied heavily on remote AWS cloud servers to execute IP control and third-party smart home integrations. With the cloud servers shutting down, stock hubs lose this capability entirely.

Harmony-NG delivers **100% feature parity and beyond**, operating entirely locally without cloud intermediaries:

1. **Lightweight Native C/POSIX Plugins**:
   - Harmony-NG includes an integrated **Plugin Architecture & 1-Click Community Marketplace**.
   - Community-developed micro-daemons run directly on the Hub (communicating over non-blocking UNIX domain sockets) to provide direct, low-latency control of popular IP and Bluetooth devices:
     - **Roku ECP**: Direct LAN discovery and keypress streaming for Roku streaming players and TVs.
     - **PlayStation 5 Wake**: Direct LAN/BT wake-up and remote power control for PS5 consoles.
     - **Android TV / Google TV**: Direct IP remote protocol integration.
   - Sockets and runtime logs reside in RAM tmpfs with zero internal flash wear. See [Plugin Architecture & Guide](docs/PLUGINS.md) and the [harmony-ng-plugins repository](https://github.com/iranl/harmony-ng-plugins).

2. **Bidirectional Home Assistant & MQTT Bridge**:
   - Built-in MQTT bridge with **Home Assistant MQTT Auto-Discovery**.
   - Integrates thousands of IP-controlled devices (Philips Hue, Sonos, Apple TV, smart lights, AV receivers) seamlessly into Harmony activities and physical remote button mappings.
   - Hub publishes real-time activity state changes, remote battery status, and button press events, and accepts activity select and remote control commands from Home Assistant.

3. **Sub-Millisecond Response Times & Total Privacy**:
   - All REST, WebSocket, MQTT, and IR/RF/Bluetooth commands execute entirely on your local network.
   - Zero telemetry, zero external network requests, and immune to cloud outages or service shutdowns.

---

## Supported Remote Hardware

Harmony-NG supports all major Logitech Harmony physical remotes:

1. **Harmony touchscreen remotes: Elite 950, Pro 2400, Ultimate family (Handheld Remotes with Screen)**:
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
     </table>
   </div>

2. **Harmony Companion & Harmony Smart Control (Screenless Remotes)**:
   - **Native zero-rooting RF support**: Communicate directly with the Hub via CC2544 2.4 GHz eQuad protocol. No USB connection, rooting, or custom firmware installation required on the remote.
   - Simply put the remote in pairing mode to register it to one of the Hub's 6 remote slots.
   - Real-time decoding of eQuad HID Keyboard (Sub-ID `0x01`) and Consumer Control (Sub-ID `0x03`) frames directly in `hub_rf`.
   - Dispatches mapped IR commands, Bluetooth HID keys, activity switches, and MQTT button events instantly with zero lag.
   - Full per-activity physical button mapping in the Web UI with custom visual skins (including home automation buttons for Companion).
   - Independent per-slot configuration (`/data/harmony/remote_slot<N>_map.json`, N = 1 to 6), one-click mapping copy between slots, and slot-specific MQTT event topics.

3. **Physical Bluetooth BLE Remotes (e.g. Homatics B25)**:
   - Fully supported via the Hub Bluetooth stack with per-activity button mapping in the Web UI.
   - *Note: When a sleeping BLE remote is pressed, the first button press wakes the remote (showing a red light on the B25) and will drop; the second button press will register once the BLE remote finishes reconnecting to the Harmony Hub.*

---

## Repository Structure

```text
.
├── android-app/            # Legacy web UI (served by the Hub) & Android Capacitor project
├── frontend/               # New web UI (Vite), built by build/build_webui.py
├── build/                  # Cross-compilation toolchains, build, and deploy scripts
│   ├── kernel6/            # Linux 6.18 LTS port: Device Tree, drivers, config, scripts
│   │   ├── ar9330_logitech_harmony-hub.dts # Hub Device Tree source
│   │   ├── drivers/        # In-tree drivers (harmony_cc2544, harmony_i2s, harmony_pimento)
│   │   ├── harmony_hub.config # Linux 6.18 kernel configuration
│   │   └── rc.sh           # Linux 6.18 PID 1 init and fallback shell script
│   ├── build_kernel6.sh    # Kernel 6.18 MIPS cross-compilation builder
│   ├── build_rootfs6.sh    # SquashFS XZ root filesystem builder
│   ├── build_btstack.sh    # MIPS32 BTstack cross-compilation script
│   ├── build_webui.py      # Frontend Vite builder and gzip compressor
│   ├── compile_all.sh      # Master build script for Hub and remote binaries
│   └── deploy_hub.py       # Hub deployment script (cross-platform Python)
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
│   ├── OFFLINE_UNBRICK_AND_ROOT_GUIDE.md # Recovery, UART, and SPI flash guide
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
│   ├── scripts/            # Hub startup (init.sh), network manager, watchdog
│   └── source/             # Clean-room native C source code
│       ├── hub_daemon.c    # Hub micro-daemon and master select() loop
│       ├── config_store.c  # Atomic JSON device/activity configuration store
│       ├── http_server.c   # Lightweight REST JSON API server
│       ├── ws_server.c     # RFC 6455 WebSocket server
│       ├── state_watch.c   # Pushes Bluetooth, remote and config changes to web UIs
│       ├── ir_i2s.c        # IR transmitter and receiver on DMA I2S driver (/dev/i2s)
│       ├── ir_encoder.c    # Protocol bit encoders (NEC, Sony, RC5, Sharp, Samsung, ...)
│       ├── rf_main.c       # hub_rf: CC2544 RF protocol engine (with rf_*.c)
│       ├── hub_btstack/    # BTstack Bluetooth HID daemon integration
│       ├── remote/         # Remote framebuffer GUI & input application (remote_ui)
│       └── hub_util.c      # Multicall utility (sntp, ota-verify, ota-channel, usbwifi, flash-image)
└── tools/
    ├── backup_hub.py       # Golden and rolling tar backups of the Hub's configuration over SSH
    ├── factory_reset.py    # Revert to stock: runs the device's factory_reset.sh
    ├── harmony_firmware.py # SUS firmware check, download, flasher & icon extractor
    ├── harmony_hid.py      # USB HID client for Hub and touchscreen remotes
    ├── install_kernel6.py  # Automated transition to Linux 6.18 LTS system
    ├── rollback_kernel6.py # Rollback tool from Linux 6.18 LTS back to stock firmware
    ├── migrate_hub_configs.py # Migrate stock configurations to current devices/activities
    ├── ota_sign.c          # Ed25519 key and signature tool for OTA manifests
    ├── remote_render/      # Draws remote screens on a PC with firmware code (PNG)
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

Building requires Linux (or WSL2) with standard build utilities and two Bootlin toolchains extracted into `build/toolchains/`:

| Toolchain | URL | SHA-256 |
|---|---|---|
| Hub, MIPS32 big-endian | `https://toolchains.bootlin.com/downloads/releases/toolchains/mips32/tarballs/mips32--uclibc--stable-2017.05-toolchains-1-1.tar.bz2` | `a75aeb0f82eaeaf1989a7dfdf80219486b5ed1470c29c6f253fbcf824922c29f` |
| Remote, ARMv5 EABI | `https://toolchains.bootlin.com/downloads/releases/toolchains/armv5-eabi/tarballs/armv5-eabi--uclibc--stable-2017.05-toolchains-1-1.tar.bz2` | `9afe6d92b2fdb5eee75c90f776374d19aa1203d5679651b289a4030dc9982036` |

```bash
# 1. Compile Linux 6.18 LTS Kernel & Rootfs for Hub:
./build/build_kernel6.sh
./build/build_rootfs6.sh

# 2. Compile Hub native userspace binaries (hub_daemon, hub_rf, hub_btstack, hub_util):
./build/compile_all.sh hub

# 3. Compile Remote binaries (ARM): remote_ui, remote_sync, themes, remote_ui.ota.gz:
./build/compile_all.sh remote

# 4. Build Web UI into payload/www, gzipped as the Hub serves it:
python3 build/build_webui.py --ui legacy   # or --ui new
```

Deploy to Hub over SSH:
```bash
python build/deploy_hub.py <HUB_IP>
```
Options include `--ui legacy|new` (default `legacy`), `--webui-only`, `--reboot`, `--dry-run` / `-n`, `--no-backup`, and `--dev-btstack`.

### Running the tests

```bash
python -m pip install pyyaml aioharmony==1.0.8
./tests/run_mock_suite.sh     # firmware tests
./tests/run_host_tools.sh     # host tools tests
```

CI runs both test suites on Python 3.13 across mock hardware with zero physical hardware dependencies.

---

## Extracting Official Remote UI Icons

The official Logitech Elite remote firmware contains about 1,350 official UI icons (activity icons, command glyphs, power toggles, device branding). You can extract all stock icons directly from the official firmware bundle (`.hfw2` SquashFS filesystem) without needing a remote connected over USB or transferring files over SSH.

### Automated Extraction During Hub Deployment
When running `python build/deploy_hub.py <HUB_IP>`, the installer checks for `build/icons.tar.gz`. If missing, it automatically prompts to download official Elite firmware (`remote_111_4.15.330.hfw2`), extract the icons, package them into `build/icons.tar.gz`, and stage them to `/cache/icons.tar.gz` on the Hub.

### Standalone Extraction Using Python
You can also extract icons or build the WebUI archive manually at any time on any platform (Windows, macOS, Linux). 7-Zip must be installed (`7z` or `7zz` on the PATH):

```bash
# Extract all official icons and build the Hub WebUI archive:
python tools/harmony_firmware.py extract-icons --archive build/icons.tar.gz

# Or extract raw PNG icons into a directory of your choice:
python tools/harmony_firmware.py extract-icons --out-dir data/remote_icons/extracted
```

---

## Backup & Restoration Safety (No Gzip)

All Hub partition backups and stock configuration restores (`tools/root_hub_usb.py`, `tools/restore_stock.py`, `tools/backup_hub.py`, `tools/install_kernel6.py`, `tools/rollback_kernel6.py`) use **plain uncompressed tar archives** (`.tar`, not `.tar.gz`).

- **Why no gzip?** Embedded MIPS BusyBox has limited RAM and flash bandwidth. Streaming uncompressed tar avoids CPU exhaustion, reduces write cycles, and prevents out-of-memory kernel panics during recovery.
- **Stock Backup Location**: `backups/stock_hub_backup_<timestamp>.tar` (and `backups/stock_hub_backup_latest.tar`).
- **Restoration**: `python tools/restore_stock.py` restores `/cache` and `/data` cleanly and reboots into configured stock firmware. To roll back a Linux 6.18 Hub to stock, use `python tools/rollback_kernel6.py <YOUR_HUB_IP> backups/<hub>-<date>`.

---

## API Documentation & OpenAPI Specification

Harmony-NG exposes an extensive local REST and WebSocket API running on port `8089`.

- **Interactive Swagger UI (GitHub Pages)**: [https://iranl.github.io/harmony-ng/](https://iranl.github.io/harmony-ng/)
  - Features real-time **"Try it out"** testing against your local Harmony Hub (e.g. `http://<hub-ip>:8089` or `http://harmony-ng-<hub_id>.local:8089`).
- **OpenAPI 3.1 Spec**: [`docs/openapi.yaml`](docs/openapi.yaml)
- **HTTP & WebSocket API Specification**: [`docs/API.md`](docs/API.md)
- **Home Assistant Integration Guide**: [`docs/HOME_ASSISTANT.md`](docs/HOME_ASSISTANT.md)
- **Development builds over OTA (nightly, pull requests, branches)**: [`docs/DEV_BUILDS.md`](docs/DEV_BUILDS.md)
- **Plugin Architecture & Developer Guide**: [`docs/PLUGINS.md`](docs/PLUGINS.md)
- **Ethernet & Network Setup Guide**: [`docs/ETHERNET_AND_NETWORK_SETUP.md`](docs/ETHERNET_AND_NETWORK_SETUP.md)

---

## License & Legal Information

This project is licensed under the **MIT License**. See [`LICENSE`](LICENSE) for complete terms.

### Attribution & Acknowledgments
This project was originally inspired by and based on the foundational research and repository created by [Ripthulhu](https://github.com/Ripthulhu) (`harmony-hub-control` and `harmony-hub-root`). We express our sincere gratitude and credit to **Ripthulhu** for the original idea, pioneering hardware investigations, and proof-of-concept groundwork before this complete architectural reimplementation and expanded feature suite was undertaken.

### Third-Party Components
- **BlueKitchen BTstack**: Dual-licensed; free for non-commercial open-source use.
- **cJSON**: MIT License (Dave Gamble and contributors).
- **stb libraries**: MIT / Public Domain (Sean Barrett).
- **Dropbear**: MIT/X11-style license (Matt Johnston).

### Trademark Disclaimer
Logitech, Harmony, and associated trademarks are the property of Logitech Europe S.A.
This project is an independent community development effort to keep working hardware out of landfills and is not affiliated with, endorsed by, or sponsored by Logitech.
