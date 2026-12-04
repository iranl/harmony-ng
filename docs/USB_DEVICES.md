# Harmony Hub - USB Devices & Hardware Compatibility Guide

This guide covers connecting external USB devices to the **Standard Harmony Hub** in USB Host mode: **USB hubs & OTG Y-splitter cables**, **USB Wi-Fi 5 sticks**, **USB flash drives**, and **USB Ethernet adapters**.

> [!NOTE]
> - **Harmony Hub Pro 2400**: Features an onboard RJ45/PoE Ethernet port (`eth1`) and keeps its Micro-USB port in **USB Device (Gadget) mode** for PC HID/console access.
> - **USB Wi-Fi 5** and **USB Flash Drive storage** require the **Linux 6.18 Hub system** (Harmony-NG v4+). **USB Ethernet** works on both Linux 6.18 and legacy stock kernels.

---

## 1. Cables & USB Hubs (Read Before Buying)

The Standard Harmony Hub has a single Micro-USB port that must simultaneously **receive 5 V power** and **act as a USB 2.0 Host (480 Mbps)**.

### Do Not Use OTG Combo Hubs
Avoid cheap "Micro-USB OTG Hubs" (all-in-one Micro-USB hubs with built-in card readers or OTG switches). Most of these contain **USB 1.1 (12 Mbps Full Speed)** hub chips instead of **USB 2.0 (480 Mbps High Speed)** chips:
- **Severe performance bottleneck** for Wi-Fi 5 adapters and USB flash drives.
- **USB Ethernet blocked**: `start_usb_eth.sh` detects USB 1.1 (`12` Mbps) devices and refuses to load network drivers because full-speed transaction-translator traffic froze the Hub on the stock kernel.

You can check the negotiated speed of connected USB devices via SSH:
```bash
cat /sys/bus/usb/devices/*/speed
# 480 = USB 2.0 High Speed (good)
# 12  = USB 1.1 Full Speed (bad — replace hub/cable)
```

### Recommended Setup: Y-Splitter OTG Cable + Normal USB 2.0/3.0 Hub
Instead of an OTG hub, use:
1. A **Micro-USB OTG Y-splitter cable** (Micro-USB male to the Hub, Micro-USB female for the 5 V power supply, USB-A female for your device or hub).
2. A **standard USB 2.0 or USB 3.0 hub** plugged into the Y-splitter's USB-A port.
   - **Powered USB hub strongly recommended** when connecting a Wi-Fi 5 stick, a USB flash drive, or multiple devices at once. The Hub's power supply alone can droop under load and cause disconnects or brownouts.
   - USB 3.0 hubs and sticks are fine — they automatically run at **USB 2.0 High Speed (480 Mbps)** on the Hub's EHCI controller.

```
   +----------------------+
   |  5 V Power Supply    |
   +----------+-----------+
              | Micro-USB (Power In)
              v
   +----------+-----------+         +-------------------------------+
   | Micro-USB OTG        | USB-A   | Standard USB 2.0 / 3.0 Hub    |
   | Y-Splitter Cable     +-------->+ (Preferably Externally Powered)|
   +----------+-----------+         +---+-----------+-----------+---+
              | Micro-USB               |           |           |
              v                         v           v           v
       +--------------+           [Wi-Fi 5]   [Flash Drive]  [USB Eth]
       | Harmony Hub  |
       +--------------+
```

---

## 2. Unsupported Modern Hardware

The Harmony Hub hardware has a **USB 2.0 (480 Mbps)** controller and runs a lean embedded Linux 6.18 kernel with only selected drivers and firmware included to fit in flash. The following **modern hardware is NOT supported**:

- **Wi-Fi 6 (802.11ax) & Wi-Fi 7 (802.11be) USB adapters**: No drivers or firmware are included (e.g., Realtek RTL8832AU/RTL8852AU, MediaTek MT7921U/MT7925U, Intel). Only **Wi-Fi 5 (802.11ac)** chipsets listed below are supported.
- **USB 2.5 Gigabit / 5 Gigabit / 10 Gigabit Ethernet adapters**: Realtek **RTL8156 / RTL8156B** (2.5GbE) and similar multi-gigabit chipsets are **not supported**. Most modern USB 3.x Gigabit adapters also draw too much power for unpowered setups while still being capped below 480 Mbps by USB 2.0. Stick to **USB 2.0 10/100 Mbps Fast Ethernet** (e.g., RTL8152 or ASIX AX88772).

---

## 3. USB Wi-Fi 5 Adapters (802.11ac, 2.4 & 5 GHz)

On the **Linux 6.18 Hub system**, a supported USB Wi-Fi 5 stick plugged in at boot replaces the Hub's built-in 2.4 GHz radio (`ath9k`) as `ath0`, unlocking **5 GHz Wi-Fi** and better range/antennas.

### How It Works
1. Enable **USB Wi-Fi Adapter** in the Web UI (**Network** page) or set `USB_WIFI_ADAPTER=1` in `/data/harmony/ethernet.conf`.
2. Plug the Wi-Fi 5 stick into your OTG Y-splitter (or powered USB hub) and **reboot** the Hub.
3. At boot (`build/kernel6/rc.sh`), the Hub switches the USB port to host mode, loads the adapter driver and firmware, and clones the Hub's built-in MAC address onto the stick so your router's DHCP reservation stays the same.
4. **Runtime fallback**: If the USB Wi-Fi stick is unplugged while running, the Hub automatically falls back to its built-in 2.4 GHz radio (`ath9k`) using your saved 2.4 GHz fallback network.

### Supported Chipsets & Vendor IDs (VIDs)

The kernel includes drivers (`build/kernel6/harmony_hub.config`) and firmware (`build/build_rootfs6.sh`) for these **Wi-Fi 5** chipset families:

| Chipset Family | Kernel Driver | Supported USB Vendor IDs (VID) & Example VID:PIDs | Notes |
| :--- | :--- | :--- | :--- |
| **Realtek RTL8812BU / RTL8822BU** | `rtw88_8822bu` | `0BDA` (Realtek), `2357` (TP-Link: `2357:012D` Archer T3U, `2357:0138` Archer T3U Plus), `0B05` (ASUS), `0846` (Netgear), `2001` (D-Link), `7392` (Edimax) | Recommended (e.g. TP-Link Archer T3U Plus) |
| **Realtek RTL8811CU / RTL8821CU** | `rtw88_8821cu` | `0BDA` (Realtek: `0BDA:C811`, `0BDA:C820`, `0BDA:B82B`), `2357` (TP-Link), `0846` (Netgear), `7392` (Edimax) | Common compact AC600 dongles |
| **Realtek RTL8812AU** | `rtw88_8812au` | `0BDA` (Realtek: `0BDA:8812`, `0BDA:881A`), `2357` (TP-Link), `0B05` (ASUS), `0846` (Netgear), `2001` (D-Link), `0E66` (Hawking) | AC1200 dual-band |
| **Realtek RTL8811AU / RTL8821AU** | `rtw88_8821au` | `0BDA` (Realtek: `0BDA:0811`, `0BDA:0820`, `0BDA:A811`), `2357` (TP-Link), `0B05` (ASUS), `0846` (Netgear), `2001` (D-Link), `7392` (Edimax) | AC600 dual-band |
| **MediaTek MT7612U** | `mt76x2u` | `0E8D` (MediaTek: `0E8D:7612`, `0E8D:7632`), `0B05` (ASUS: `0B05:17EB`, `0B05:1833`), `0846` (Netgear: `0846:9053`), `057C` (AVM: `057C:8503`), `2357` (TP-Link: `2357:0137`), `7392` (Edimax: `7392:B711`) | Big-endian safe, upstream `mt76` |
| **MediaTek MT7610U** | `mt76x0u` | `148F` (Ralink/MediaTek: `148F:7610`, `148F:761A`), `0E8D` (MediaTek: `0E8D:7610`, `0E8D:7630`, `0E8D:7650`), `2357` (TP-Link: `2357:0105`, `2357:010B`, `2357:0123`), `0B05` (ASUS: `0B05:17D1`), `2001` (D-Link: `2001:3D02`), `057C` (AVM: `057C:8502`), `7392` (Edimax: `7392:A711`) | AC450 / AC600 |

> [!TIP]
> Many manufacturers reuse model names across hardware revisions with different chipsets (for example, TP-Link v1 vs v2/v3). Always verify the chipset or USB VID:PID before buying, or choose a model known to use one of the chipsets above.

---

## 4. USB Flash Drives (Data & Cache Expansion)

On the **Linux 6.18 Hub system**, you can move the Hub's writable `/data` overlay and `/cache` (icons, plugins, logs) onto a USB flash drive (`build/kernel6/usb_storage.sh`).

- **Supported Hardware**: Any standard **USB 2.0 or USB 3.0 Mass Storage (`Class 08`)** flash drive (no special VID required). A reliable 16 GB–32 GB USB 3.0 stick works well (runs at USB 2.0 480 Mbps).
- **Formatting**: Managed from the Web UI (**USB Storage** card) or `/api/usb-storage`. The Hub formats the stick as **`ext4`** (erasing all existing data on the stick) and copies `/overlay/upper` and `/cache` to it.
- **Important**: Once enabled, the USB flash drive **must stay plugged in** while the Hub runs. Booting without the stick enters rescue mode (`usb-missing`: Wi-Fi and SSH only, no Harmony-NG).

---

## 5. USB Ethernet Adapters

See the [**Ethernet & Network Setup Guide**](ETHERNET_AND_NETWORK_SETUP.md) for full configuration, static IP failover, and troubleshooting details.

### Supported Chipsets & Vendor IDs (VIDs)

| Chipset Family | Kernel Driver | Supported USB Vendor IDs (VID) & Example VID:PIDs | Notes |
| :--- | :--- | :--- | :--- |
| **Realtek RTL8152 / RTL8153** | `r8152` | `0BDA` (Realtek: `0BDA:8152`, `0BDA:8153`), `2357` (TP-Link: `2357:0601`) | **Recommended**: RTL8152B (10/100 Mbps) is tested and reliable. |
| **ASIX AX88772 / AX88772B / AX88178** | `asix` | `0B95` (ASIX: `0B95:7720`, `0B95:772A`, `0B95:772B`, `0B95:1780`), `077B` (Linksys: `077B:2226`), `0846` (Netgear: `0846:1040`) | Common USB 2.0 10/100 Mbps adapters. |
| **ASIX AX88179 / AX88178A** | `ax88179_178a` | `0B95` (ASIX: `0B95:1790`, `0B95:178A`) | Gigabit chipset (capped at USB 2.0 480 Mbps). |
| **SMSC / Microchip LAN95xx** | `smsc95xx` | `0424` (SMSC: `0424:9500`, `0424:EC00`, `0424:9505`) | Common in embedded USB Ethernet boards. |
| **Davicom DM96xx** | `dm9601` | `0A46` (Davicom: `0A46:9601`, `0A46:9620`) | Legacy USB 2.0 10/100 Mbps adapters. |
| **Generic CDC-Ethernet / CDC-NCM** | `cdc_ether`, `cdc_ncm` | USB Class `02`, Subclass `06` / `0D` | Standard class-compliant adapters. |
| **Realtek RTL8150** | `rtl8150` | `0BDA` (`0BDA:8150`) | **Blocked**: USB 1.1 (12 Mbps) full-speed device; refused by speed guard. |

**Not supported**: Modern 2.5GbE / 5GbE USB adapters (such as Realtek **RTL8156 / RTL8156B**).

---

## 6. Where to Buy (Amazon.de Links)

| Category | Product | Notes | Link (Amazon.de) |
| :--- | :--- | :--- | :--- |
| **OTG Y-Splitter Cable** | PremiumCord Micro-USB OTG Y-Adapter Cable | Connects Hub (Micro-USB male), 5 V PSU (Micro-USB female), and USB-A hub/device | [Buy on Amazon.de](https://www.amazon.de/dp/B07NSQ56J9) |
| **USB 2.0 Hub (Compact)** | StarTech.com 4-Port USB 2.0 Mini Hub | Compact 480 Mbps USB 2.0 hub (for low-power setups) | [Buy on Amazon.de](https://www.amazon.de/dp/B0DJC1X4GK) |
| **Powered USB Hub (Recommended)** | Powered USB Hub with Individual Switches & PSU | External power supply prevents brownouts with Wi-Fi 5 + Flash Drive | [Buy on Amazon.de](https://www.amazon.de/dp/B0GV3DCWXM) |
| **USB Wi-Fi 5 Stick** | TP-Link Archer T3U Plus (AC1300) | Uses `rtw88_8822bu` (`2357:0138`), external high-gain antennas, 2.4 & 5 GHz | [Buy on Amazon.de](https://www.amazon.de/dp/B0859M539M) |
| **USB Flash Drive** | SanDisk Ultra Flair 32 GB (USB 3.0) | Runs at USB 2.0 480 Mbps; durable metal body for `ext4` data/cache storage | [Buy on Amazon.de](https://www.amazon.de/dp/B015CH1JIW) |
| **USB Ethernet (for Hub/Y-Cable)** | USB 2.0 to RJ45 Ethernet Adapter | Standard USB-A 10/100 Mbps adapter for use with a Y-splitter or hub | [Buy on Amazon.de](https://www.amazon.de/dp/B00NLL10P4) |
| **USB Ethernet (All-in-One OTG)** | Micro-USB OTG Ethernet Adapter with Power Cable | Verified RTL8152B (`0BDA:8152`) all-in-one cable for Ethernet-only setups | [Buy on Amazon.de](https://www.amazon.de/dp/B0G25K13VY) |
