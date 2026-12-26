# Logitech Harmony Hub & Physical Remotes RF Protocol Specification

## 1. Overview & Architecture

Logitech Harmony Hub communicates locally with paired physical remotes, including the touchscreen remotes (**Harmony Elite 950**, **Harmony Ultimate**, **Harmony Pro 2400**), **Harmony Companion**, and **Harmony Smart Control**, using a proprietary 2.4 GHz RF protocol implemented on **Texas Instruments CC2544** 2.4 GHz RF SoCs. The host processors communicate with the CC2544 over synchronous SPI via the `/dev/rfspi` character device.

```
+------------------------------------+              2.4 GHz eQuad RF Link             +------------------------------------+
|       Harmony Hub (Host Mode)      |                                                |   Harmony Remotes (Device Mode)    |
|                                    |                                                |                                    |
| Atheros AR9330 SoC (MIPS 24Kc)    |                                                | • Touchscreen: DaVinci DM365 ARM   |
|   |                                |                                                | • Companion/Smart: CC2544/MCU      |
|   | /dev/rfspi (SPI Master)        |                                                |   |                                |
|   v                                |                                                |   v                                |
| TI CC2544 (Host / Dongle Firmware) | <============================================> | TI CC2544 (Device Firmware)        |
+------------------------------------+                                                +------------------------------------+
```

---

## 2. Hardware Interfaces & Kernel Drivers

### 2.1 Hub (`cc2544.ko` on Atheros AR9330)
- **Shared SPI Bus**: The Atheros AR9330 SoC multiplexes SPI lines between the CC2544 radio and the NOR flash memory (`ar7240_flash_spi_down()` / `ar7240_flash_spi_up()`).
  - **CRITICAL CONSTRAINT**: Multiple processes must **never** open `/dev/rfspi` concurrently. Doing so corrupts the SPI arbiter register, hangs the NOR flash bus, and freezes the kernel.
- **Interrupts**: GPIO 14 (mapped to IRQ 46 / `0x2E`) handles CC2544 data-ready notifications.
- **Kernel I/O Model**: `cc2544.ko` does not implement `.poll` or `.select`. `read()` on `/dev/rfspi` blocks until an IRQ fires. Dedicated worker threads are required.

### 2.2 Remote (`cc2544_remote.ko` on TI DaVinci DM365)
- **Dedicated SPI**: The DM365 communicates over a dedicated SPI bus without flash bus multiplexing.
- **Interrupts**: CC2544 IRQ triggers `cc2544_spi_notif_interrupt`.
- **Kernel I/O Model**: `cc2544_remote.ko` ignores `O_NONBLOCK` and does not support `select`/`poll`. `read()` blocks until a packet arrives.

---

## 3. SPI Framing & Transport Layer

The SPI driver inspects byte 0 of every incoming or outgoing transfer to determine packet length:

| Report ID (Byte 0) | Packet Size | Description |
| :--- | :--- | :--- |
| `0x10` | 7 bytes | HID++ Short Report (Command / Link Event / Control) |
| `0x11` | 20 bytes | HID++ Long Report (Pipe table query response / info) |
| `0x12` | 30 bytes | HID++ Very Long Report (**Hub Host-Mode Data Frame**) |
| `0x20` | 32 bytes | Vendor Extended Report (**Remote Device-Mode Data Frame**) |

### 3.1 Hub Host Framing (30-byte Report `0x12`)
In stock `hal_hub` (`libhal/rf/hot.c`, host mode `DAT_00466f70 == 0`), all bidirectional air messages between Hub CPU and CC2544 use **Report `0x12`**:

```
+--------+--------+----------+----------+--------+--------------------------+
| Byte 0 | Byte 1 |  Byte 2  |  Byte 3  | Byte 4 |       Bytes 5..29        |
|  0x12  |  Slot  | Hdr/Seq  | Msg Type | Flags  |     Payload (25 bytes)   |
+--------+--------+----------+----------+--------+--------------------------+
```
- **Byte 0 (`0x12`)**: Report ID.
- **Byte 1 (`Slot`)**: Destination or source remote slot (`0x01` for Slot 1, `0x02` for Slot 2).
- **Byte 2 (`Hdr/Seq`)**: Header flags and sequence number:
  - `0x50 | (seq & 0x0F)`: every frame `rf_build_frame()` builds (Hub and remote), whether or not it asks for an ACK.
  - `0x40 | (seq & 0x0F)`: `RF_MSG_ACK` frames.
  - `0x60 | ...`: the windowed RF OTA data frames (section 5.2, "RF OTA transfer").
  - Whether a frame wants an ACK is decided by the flags byte (`RF_FLAG_ACK_REQ`), not by this byte.
- **Byte 3 (`Msg Type`)**: Harmony / eQuad message type identifier (`RF_MSG_*`).
- **Byte 4 (`Flags`)**: Protocol control flags (e.g. `0x00` normal, `0x01` ACK_REQ, `0x02` IS_ACK).
- **Bytes 5..29**: 25-byte application payload.

### 3.2 Touchscreen Remote Device Framing (32-byte Report `0x20`, Sub-ID `0x12`)
In stock `hal_remote` (`libhal/rf/hot.c`, device mode `DAT_0003b530 == 1`), the CC2544 on screened remotes operates in device mode. All application data frames over `/dev/rfspi` use **Report `0x20`** with Sub-ID `0x12`:

```
+--------+--------+--------+--------+----------+----------+--------+--------------------------+
| Byte 0 | Byte 1 | Byte 2 | Byte 3 |  Byte 4  |  Byte 5  | Byte 6 |       Bytes 7..31        |
|  0x20  |  0x21  |  0x12  |  0x01  | Hdr/Seq  | Msg Type | Flags  |     Payload (25 bytes)   |
+--------+--------+--------+--------+----------+----------+--------+--------------------------+
```
- **Byte 0 (`0x20`)**: Vendor Report ID.
- **Byte 1 (`0x21`)**: `(Pipe & 0x0F) | PowerMode`:
  - `PowerMode = 0x20` (Active mode).
  - `Pipe = 0x01` (Hub downlink pipe).
- **Byte 2 (`0x12`)**: Sub-ID discriminator for Harmony application messaging. A Hub frame from an nRF52840 dongle Hub carries `0x13` instead (section 7.4); `remote_ui` takes both (`RF_IS_HUB_SUBID`).
- **Byte 3 (`0x01`)**: Pipe/Slot routing identifier.
- **Byte 4 (`Hdr/Seq`)**: `0x50 | (seq & 0x0F)` on every frame `rf_build_frame()` builds, `0x40 | (seq & 0x0F)` on `RF_MSG_ACK` frames (as in section 3.1; the ACK request is bit 0 of the flags byte).
- **Byte 5 (`Msg Type`)**: Harmony / eQuad message type.
- **Byte 6 (`Flags`)**: Protocol control flags.
- **Bytes 7..31**: 25-byte application payload.

### 3.3 Companion & Smart Control Screenless Remote Framing (Report `0x20`, Sub-ID `0x01` & `0x03`)
Screenless remotes (Harmony Companion and Smart Control) communicate directly via eQuad HID uplink frames over Report `0x20` rather than the bidirectional application protocol:

#### 1. HID Keyboard / Keypad Reports (Sub-ID `0x01`)
```
+--------+---------------+--------+-----------+---------------+-----+---------------+
| Byte 0 |    Byte 1     | Byte 2 |  Byte 3   |    Byte 4     | ... |    Byte 9     |
|  0x20  | 0x20 | PipeId |  0x01  | Modifiers | Keycode slot1 | ... | Keycode slot6 |
+--------+---------------+--------+-----------+---------------+-----+---------------+
```
- **Byte 0 (`0x20`)**: Vendor Report ID.
- **Byte 1**: `0x20 | (pipe & 0x0F)` (`0x21` for Slot 1, `0x22` for Slot 2).
- **Byte 2 (`0x01`)**: Sub-ID discriminator for standard HID Keyboard reports.
- **Byte 3**: Modifier bitmask (Ctrl, Shift, Alt, GUI).
- **Bytes 4..9**: Up to 6 simultaneous HID keycodes (e.g. `0x04` KeyA..`0x1D` KeyZ, `0x1E` KEY_1..`0x27` KEY_0, `0x28` KEY_ENTER, `0x76` KEY_MENU). Harmony Smart Keyboard fills this array right-to-left from Byte 9 down to Byte 4, so a single key press appears in Byte 9 with Bytes 4..8 set to `0x00`. All zeros indicate button release.

#### 2. HID Consumer Control Reports (Sub-ID `0x03`)
```
+--------+---------------+--------+------------+------------+
| Byte 0 |    Byte 1     | Byte 2 |   Byte 3   |   Byte 4   |
|  0x20  | 0x20 | PipeId |  0x03  | Usage (LE) | Usage (LE) |
+--------+---------------+--------+------------+------------+
```
- **Byte 0 (`0x20`)**: Vendor Report ID.
- **Byte 1**: `0x20 | (pipe & 0x0F)` (`0x21` for Slot 1, `0x22` for Slot 2).
- **Byte 2 (`0x03`)**: Sub-ID discriminator for HID Consumer Control reports.
- **Bytes 3..4**: 16-bit little-endian HID consumer usage code (e.g. `0x00E9` Volume Up, `0x00EA` Volume Down, `0x00E2` Mute, `0x00B5` Scan Next, `0x00B6` Scan Prev, `0x00CD` Play/Pause). `0x0000` indicates button release.

### 3.4 Active Dongle Sync Pulse (10 bytes)
On a display wake, a key wake, after a resume and every 2 s while the link is lost with the screen on, the CC2544 radio's frequency-hopping spread-spectrum (FHSS) engine must synchronize with the Hub beacon:
```
12 01 00 00 00 00 00 00 00 00
```
- Writing this 10-byte pulse to `/dev/rfspi` triggers `libhal_getactivedongle` on CC2544, aligning the channel-hopping sequence. `remote_ui` sends a quick sync query (`RF_MSG_SYNC_REQUEST`) 5 ms after it, and skips the pulse during a config sync or an RF OTA.
- At start `remote_ui` writes two other 10-byte packets instead, `12 00 01 00 00 00 00 00 00 00` and `12 01 01 00 00 00 00 00 00 00`.
- The Hub writes the `12 01 00 ...` pulse too, during a stop-and-wait RF OTA, after the 3rd, 7th and 11th failed try of a chunk.

---

## 4. CC2544 Control & Pairing Commands

### 4.1 Subsystem Initialization
- **Init Command** (`10 FF 80 00 00 01 00`): Wakes and initializes CC2544 messaging engine.
- **Factory RF test step** (`10 FF 80 FD 01 00 00`): steps the CC2544 to its next factory test mode; reply `10 FF 80 FD 01 <mode> 00`. Logitech's firmware sends it only from the hidden factory test menu (`rf.test`), which names the modes: `0` RX sweep, `1`-`3` TX unmodulated at 2405/2444/2474 MHz, `4`-`6` TX modulated at the same channels, `7`-`9` RX at those channels, `10` TX sweep unmodulated, `11` ready. A reboot clears it. Not for normal operation: on the remote, from the fifth write since boot the link stays lost (`10 01 41 04 47`). Only `01` is accepted (`00` is rejected with `10 FF 8F 80 FD 03 00`). `remote_ui` does not send it.
- **Firmware Version Query** (`10 FF 81 F1 01 00 00`): Returns firmware version. Reply: `10 FF 81 F1 01 <ver> 00` (e.g. `0x27` = v39.00).

### 4.2 Power Mode Management
- **Set Power Mode** (`20 <mode> 00 00 00 00 00`, `hot_set_powermode()` in `libhal/rf/hot.c`, same on Hub and remote):
  - `0x20` (`RF_PM_ACTIVE`): normal operation. Stock sets it when its HOT state machine enters Idle; harmony-ng at start.
  - `0x30` (`RF_PM_TRANSFER`): for the whole of a transfer. Stock sets it when the state machine leaves Idle (`hot_Idle.exit`) and goes back to `0x20` 500 ms after the last object (`hot_CoolDown`). In this mode the remote's CC2544 fetches the Hub's queued frames by itself, about one every 4 ms on a Harmony Ultimate; in `0x20` it gets one only in the acknowledgement of a frame it transmits. harmony-ng uses it for the whole of every RF OTA, stop-and-wait or windowed: the Hub sets it on its own CC2544 before `RF_MSG_OTA_START`, the remote on its own radio when it accepts `RF_MSG_OTA_START`, and each goes back to `0x20` when the update ends or fails (measured: 250 frames/s with no remote transmission, against 7/s in `0x20`).
  - `0x40`: not used by stock; on a Harmony Ultimate the remote stops answering until `0x20` is set again.
  - A remote in device mode puts the current mode in byte 1 of every frame it sends (`mode | pipe`, section 3.2).

### 4.3 Pipe & Paired Device Table
Query command: `10 FF 83 B5 <pipe> 00 00`:
- **Hub Responses (`11 FF 83 B5 <pipe> ...`)**:
  - `pipe 0x03`: Hub's own 4-byte RF address (`11 FF 83 B5 03 <addr:4> ...`).
  - `pipe 0x20..0x25`: Slot identification / EquadID (`11 FF 83 B5 2n <2 bytes> <EquadID:2> ...`: `hub_rf` reads it from bytes 7..8 of the reply, high byte first). The EquadID names the hardware family, not the product. The list the stock Hub firmware knows (`pimento_rfthread`):
    - `0x4021` "Juniper": every touchscreen remote (Harmony Ultimate, Ultimate One, Ultimate Home, Elite, 950). The product is the remote's skin id (the `skin` record of its `mfg` partition), which a harmony-ng remote reports in `RF_MSG_UNIT_ID`. The stock Hub logs "Paired Remote is not Juniper" when no slot has `0x4021`; the stock button maps use the same number as a prefix (`16417Activity<id>`, 16417 = `0x4021`).
    - `0x401E` "Sprite": Harmony Smart Control (stock firmware, no skin id).
    - `0x4026`, `0x4027` "Sprite": Harmony Companion (stock firmware, no skin id).
    - `0x4024`: handled by a thread of its own in the stock Hub; the product is not identified.
    - `0x880E`: the Logitech USB dongle.
    - Any other id: an unpaired pipe.

  Skin ids of the Juniper products, as the stock remote UI names them (`harmony.lua`, `MODEL_NAME`); any other skin is "Harmony Touch" there. `0x63` appears once in the stock UI, in a provisioning check, without a name. The stock UI picks its "hops" layout for `0x6F` and `0x70` and "juniper" for the others.

  | Skin | Product | `model` in the RF status |
  | --- | --- | --- |
  | `0x64` (100) | Harmony Ultimate | `ultimate` |
  | `0x66` (102) | Harmony Ultimate One | `ultimate_one` |
  | `0x69` (105), `0x6C` (108) | Harmony Ultimate Home | `ultimate_home` |
  | `0x6F` (111) | Harmony Elite | `elite` |
  | `0x70` (112) | Harmony 950 | `950` |
  | `0x74` (116) | Harmony Pro 2400 Remote | `pro_2400` |
  | other | Harmony Touch | `touch` |
  - `pipe 0x30..0x35`: Remote 4-byte RF address for slot (`11 FF 83 B5 30 <addr:4> ...`).
  - `pipe 0x40..0x45`: Remote name string for slot (`11 FF 83 B5 40 <len> <name...>`).
- **Remote Responses**:
  - `pipe 0x03`: Remote's own 4-byte RF address.
  - `pipe 0x20`: Paired Hub 4-byte RF address (located at bytes 12..15 of response).

### 4.4 Pairing State Machine
- **Open Pairing Lock (Hub)**: `10 FF 80 B2 01 00 <duration>` (e.g. `0x1E` = 30 seconds). Opens pairing window on Hub.
  The command has no slot: the CC2544 picks the pipe of the new remote. For a pairing into a
  chosen slot (`POST /api/rf/pair?slot=N`) `hub_rf` maps that pipe to the slot afterwards
  (`rf_slot_map_claim_pipe()`, table in `/data/harmony/rf_slot_map.txt`): the pipe that holds an
  EquadID in the pipe-table reply after the pairing and held none when the window opened. The
  order of the radio events does not matter (a frame of the new remote can come before the
  `4A`); a lock that closes without a pairing, a cancel or a timeout places nothing. Byte 1 of every frame,
  link status, NAK and pipe-table reply names the pipe; `rf_spi.c` turns it into the slot and back.
- **Request Pairing (Remote)**: `10 FF 80 B2 01 01 00`. Initiates bidirectional handshake from Remote.
- **Close Pairing Lock (Hub)**: `10 FF 80 B2 02 00 00`. Closes pairing window.
- **Unpair Slot**: `10 FF 80 B2 03 <pipe> 00` (`0x01` to `0x06`). The CC2544 has six pipes
  (pipe table `0x20..0x25`). `hub_rf` sends the pipe of the slot, and for "every remote" one
  command per pipe, as the stock `libhal_rf_command_unpair` does (it never sends index `0x00`
  either). An `RF_MSG_UNPAIR_NOTIFY` goes first, only to slots that hold a touchscreen remote (a Companion
  or Smart Control does not handle it).
- **Clear Bonding (Remote)**: when it is unpaired, `remote_ui` writes `10 FF 80 D0 01 00 00`, then the 20-byte reports `11 FF 82 B5 20 00 ...` and `11 FF 82 B5 30 00 ...` (zeroed pipe entries), then `10 FF 80 D0 00 00 00`, 50 ms apart (`cc2544_clear_bonding()`).

### 4.5 Hardware Link Events & Notifications
- **Link Status Event** (`10 <slot> 41 04 <status> <wpid_lo> <wpid_hi>`):
  - `status & 0x40 != 0`: Link **LOST** (`0x47`, `0x40`).
  - `status & 0x40 == 0`: Link **ESTABLISHED** (Remote: `0x07`, `0x0B`; Hub: `0x87`).
  - `<wpid_lo> <wpid_hi>`: wireless product ID of the peer, little-endian, as in the HID++ 1.0 device connection notification. The Remote reports `0B 88` (the Hub, `0x880B`); the Hub reports `21 40` (the touchscreen remote, `0x4021`). The bytes stay the same whether the link is lost or established, so they carry no signal level. An unpaired remote reports status `00` with peer `00 00`; `remote_ui` treats a frame with peer `00 00` as lost (no peer).
- **Hardware TX Status Report** (`20 <slot> 42 <status>`):
  - `status == 0x00`: The remote's radio received the packet. The remote application can still drop it, so this does not count as delivery; only `RF_MSG_ACK` does.
  - `status != 0x00`: TX failure / drop (`0x01` while the link is lost).
- **Pairing Notification** (`10 <slot> 4A <code> <status> ...`):
  - Hub: `code == 0x00` and `status == 0x00` means a remote was paired (`hub_rf` then reads the pipe table and closes the pairing lock); `code >= 0x01` with `status == 0x00` means the pairing lock is open.
  - Remote: `status == 0x00` completes pairing on the slot in byte 1; the remote then asks for a full config. `status == 0x01` means the attempt did not complete (the stock Hub `hal` logs a non-zero status as an error code); the remote does not stop there and asks again. Any other status ends the pairing attempt as failed.
- **Error / NAK** (`10 <slot> 8F <sub-id of the refused send> .. <err> ..`, error code in byte 5): the CC2544 refused a write. `hub_rf` counts them per slot (`naks` in `slots[].link` of `GET /api/rf/status`).

### 4.6 Readable Registers (no RSSI)
A sweep of every HID++ 1.0 short (`10 FF 81 <reg> 00 00 00`) and long (`10 FF 83 <reg> 00 00 00`) register read returned error `10 FF 8F <sub> <reg> 02 00` (invalid register) except for the registers below. `0xF1` returns error `03` without its parameter (see §4.1). Neither CC2544 exposes RSSI or link quality.

| Register | Hub | Remote |
| :--- | :--- | :--- |
| `81 00` | `00 01 00`: notification flags, set by the Init Command | error `02` |
| `81 01`, `81 03` | `00 00 00` | error `02` |
| `81 02` | `00 01 00` (on Unifying receivers, the number of connected devices) | error `02` |
| `81 D0` | `00 00 00` | `00 00 00` before `remote_ui` starts, `01 00 00` after |
| `81 D2` | error `02` | `00 00 0D`, constant while the link alternates between lost and established |
| `81 E6`, `81 F0` | `00 00 00` | error `02` |
| `83 B3` | Device activity: byte 4 + n is an 8-bit counter of payload frames received from slot n + 1 | error `02` |
| `83 B5 <pipe>` | §4.3 | §4.3; pipe `0x02` also answers |
| `83 FD` | error `02` | all zero |

On the Hub, `83 B3` advanced by exactly the number of `SYNC_REQUEST` frames that `hub_rf` received from slot 1, so it counts uplink frames, not attempts.

---

## 5. Application Layer Protocol (Harmony / eQuad)

All application messages are encapsulated in the payload section of Report `0x12` (Hub) or Report `0x20` (Remote).

### 5.1 Message Type Definitions
| Type Code | Constant | Direction | Description |
| :---: | :--- | :---: | :--- |
| `0x0A` | `RF_MSG_ACTIVITY_SYNC` | Hub -> Remote | Current active activity state notification |
| `0x0B` | `RF_MSG_ACTIVITY_LIST_CHUNK` | Hub -> Remote | Activity list sync item chunk (ACK'd) |
| `0x0C` | `RF_MSG_DEVICE_LIST_CHUNK` | Hub -> Remote | Device list sync item chunk (ACK'd) |
| `0x0D` | `RF_MSG_BUTTON_LIST_CHUNK` | Hub -> Remote | Screen button list sync chunk (ACK'd) |
| `0x0E` | `RF_MSG_SETTINGS_PUSH` | Hub -> Remote | Remote display, timeout, and sensor settings push (ACK'd) |
| `0x0F` | `RF_MSG_CONFIG_END` | Hub -> Remote | Open (clear) or close (complete) a config push (ACK'd) |
| `0x10` | `RF_MSG_TIME_SYNC` | Hub -> Remote | Epoch time, timezone, and Hub RF address sync |
| `0x11` | `RF_MSG_STEP_LIST_CHUNK` | Hub -> Remote | Activity macro step list chunk (ACK'd) |
| `0x12` | `RF_MSG_DEVICE_CMD_CHUNK` | Hub -> Remote | Device command name for device browsing (ACK'd) |
| `0x13` | `RF_MSG_DEVICE_CMD_INDEX` | Remote -> Hub | Send a browsed device command by index |
| `0x14` | `RF_MSG_BUTTON_PRESS` | Remote -> Hub | Physical button press/release event |
| `0x15` | `RF_MSG_ACTIVITY_REQUEST` | Remote -> Hub | Request to switch active activity |
| `0x16` | `RF_MSG_DEVICE_CMD_REQUEST` | Remote -> Hub | Request direct device command execution |
| `0x17` | `RF_MSG_SYNC_REQUEST` | Remote -> Hub | Request quick state sync (`0x01`) or full config (`0x02`) |
| `0x18` | `RF_MSG_BATTERY_STATUS` | Remote -> Hub | Remote battery percentage, voltage (mV), and charging flag |
| `0x19` | `RF_MSG_REMOTE_CONFIG_BACKUP` | Remote -> Hub | Remote settings backup push to Hub |
| `0x1A` | `RF_MSG_VERSION_REPORT` | Remote -> Hub | Remote software and config version report |
| `0x1B` | `RF_MSG_UNPAIR_NOTIFY` | Both | The sender is about to drop the pairing. No payload. The Hub ACKs the remote's notice and then removes the slot; the remote clears its bonding and its stored config without an ACK |
| `0x1C` | `RF_MSG_CONFIG_PULL_REQ` | Hub -> Remote | Ask the remote to send its settings (`RF_MSG_REMOTE_CONFIG_BACKUP`); `/api/rf/pull-config` |
| `0x1D` | `RF_MSG_SLEEP_REQ` | Hub -> Remote | Suspend now (on battery); `/api/rf/sleep`. The remote ACKs it, then blanks the screen and suspends, unless a config sync, an update, a pairing or an activity switch is running |
| `0x1E` | `RF_MSG_ACK` | Both | Application-level acknowledgment (by SEQ) |
| `0x1F` | `RF_MSG_PING` | Both | Keepalive; both ends handle it, current firmware sends it from neither |
| `0x22` | `RF_MSG_OTA_START` | Hub -> Remote | Start OTA binary update (size, chunks) |
| `0x23` | `RF_MSG_OTA_CHUNK` | Hub -> Remote | Stop-and-wait OTA chunk: index, length, up to 22 data bytes (`RF_OTA_CHUNK_BYTES`) |
| `0x24` | `RF_MSG_OTA_BLOCK_ACK` | Remote -> Hub | Defined, not used: OTA chunks are acknowledged with `RF_MSG_ACK` |
| `0x25` | `RF_MSG_OTA_END` | Hub -> Remote | OTA transfer complete and checksum verify |
| `0x26` | `RF_MSG_ICON_START` | Hub -> Remote | Custom icon transfer initiate: type (byte 0), size (1-2), chunks (3-4), id (5-24, zero-terminated); no checksum here. The id must be 1-19 characters of `A-Z a-z 0-9 _ -` (`rf_icon_id_valid()`); otherwise the remote answers status `0x05` and drops the transfer. Other ACK status values: `0x00` ready for the chunks, `0x03` cannot open its temporary file, `0x04` it already has this icon with the same size (the Hub then sends no chunks). Icons are at most 16384 bytes |
| `0x27` | `RF_MSG_ICON_CHUNK` | Hub -> Remote | Custom icon PNG data chunk: index (bytes 0-1), length (2), up to 22 data bytes (3-24). The Hub asks for an ACK on every 4th chunk and the last, 15 ms between chunks |
| `0x28` | `RF_MSG_ICON_END` | Hub -> Remote | Custom icon transfer complete: CRC16-CCITT of the PNG (bytes 0-1, little-endian) to verify; saved as `/data/assets/custom/{type}_{id}.png` and `/data/assets/custom/{id}.png` (type `activity`, `device` or `button` from byte 0 of `RF_MSG_ICON_START`: `0`, `1`, `2`; the Hub sends `0`). ACK status: `0x00` saved, `0x01` CRC or size wrong, `0x03` could not be saved |
| `0x29` | `RF_MSG_OTA_REQUEST` | Remote -> Hub | The remote asks the Hub to start an RF OTA (Settings, Firmware Update). The Hub's ACK status: `0x00` started, `0x01` could not start, `0x02` busy (an update is already running or being prepared) |
| `0x2A` | `RF_MSG_UPDATE_NOTIFY` | Hub -> Remote | A config or firmware update is waiting for the remote: flags (byte 0: bit 0 = the Hub's config version differs from the remote's, bit 1 = the Hub has a newer remote firmware), Hub config version (1), firmware version major, minor, patch (2-4). Sent after a version report and by `/api/rf/push-config`, only when a flag is set; the remote ACKs it |
| `0x2B` | `RF_MSG_ACT_DEVICES_CHUNK` | Hub -> Remote | Devices one activity uses (ACK'd); sent only to remotes that report `RF_CAP_ACT_DEVICES` |
| `0x2C` | `RF_MSG_NAME_TAIL_CHUNK` | Hub -> Remote | Rest of an activity/device name or on-screen button label (ACK'd); capability-gated (see below) |
| `0x2D` | `RF_MSG_HELP_REQUEST` | Remote -> Hub | Help: repair the running activity |
| `0x2E` | `RF_MSG_HELP_STATUS` | Hub -> Remote | Help progress, or a device to ask about (ACK'd except a repeated "started"); sent only in reply to `RF_MSG_HELP_REQUEST` |
| `0x2F` | `RF_MSG_HELP_ANSWER` | Remote -> Hub | Help: whether a device is on (ACK'd) |
| `0x30` | `RF_MSG_WAKE` | Hub -> Remote | Turn the screen on (ACK'd); a remote in light standby still receives frames. Remotes without it drop it as unknown and send no ACK |
| `0x31` | `RF_MSG_UNIT_ID` | Remote -> Hub | The remote's factory unit id and skin id (ACK'd); sent right after every `RF_MSG_VERSION_REPORT` by remotes that report `RF_CAP_UNIT_ID`. A Hub without it drops the frame as unknown |
| `0x32` | `RF_MSG_BUTTON_ICON` | Hub -> Remote | The icon of an on-screen button, right after its `RF_MSG_BUTTON_LIST_CHUNK` (ACK'd); only for remotes that report `RF_CAP_BUTTON_ICONS` |
| `0x33` | `RF_MSG_SLEEP_REQUEST` | Remote -> Hub | Sleep Timer: start, cancel or ask about the Hub's sleep timer (issue #338) |
| `0x34` | `RF_MSG_SLEEP_STATUS` | Hub -> Remote | Sleep Timer: the timer's state (ACK'd); the reply to `RF_MSG_SLEEP_REQUEST`, and sent unasked when the timer changes (the status bar icon) |
| `0x35` | `RF_MSG_ACT_FLAGS` | Hub -> Remote | An activity's screen options: number pad off, favourites on, favourites as icons, navigation keys (ACK'd); only to remotes that report `RF_CAP_ACT_UI_OPTS` |
| `0x36` | `RF_MSG_CONFIRM_KEY` | Hub -> Remote | Keys that ask to be pressed again before they act (ACK'd); only to remotes that report `RF_CAP_BUTTON_LAYOUT` |
| `0x37` | `RF_MSG_UI_STATE` | Hub -> Remote | The reported state of commands on the remote's buttons and device rows (ACK'd); only to remotes that report `RF_CAP_UI_STATE` |
| `0x38`, `0x39` | (reserved) | | Set aside for the remote's IR emitter (#682), which uses the blob frames and `0x43` instead; not to be used for anything else |
| `0x3A` | `RF_MSG_HA_DEVICE` | Hub -> Remote | A Home Assistant device's commands by kind (ACK'd); only to remotes that report `RF_CAP_HA_DEVICES` (5.3) |
| `0x3B` | `RF_MSG_HA_TEXT` | Hub -> Remote | A Home Assistant device's group or area, a command's label or a `select` option (ACK'd); only to remotes that report `RF_CAP_HA_DEVICES` (5.3) |
| `0x3C` | `RF_MSG_HA_BRIDGE` | Hub -> Remote | Whether the Home Assistant bridge is connected, and the icons chosen for Home Assistant (ACK'd); only to remotes that report `RF_CAP_HA_DEVICES` (5.3) |
| `0x3D` | `RF_MSG_HA_VALUE` | Remote -> Hub | Send a Home Assistant `slider` or `select` command with a value from the device pages (ACK'd, 5.3) |
| `0x3E` | `RF_MSG_HA_STATE` | Hub -> Remote | A Home Assistant device's state: availability, power, level, volume, mute, input, a light's white and colour, and a thermostat's mode, fan speed and room temperature (ACK'd); only to remotes that report `RF_CAP_HA_DEVICES` (5.3) |
| `0x3F` | (reserved) | | Taken by a proposal not on main yet (avias8's Now Playing, #959); not to be used for anything else |
| `0x40` | `RF_MSG_BLOB_START` | Both | Start of a blob transfer (ACK'd), a plugin package (remote plugins, only to remotes that report a theme or plugin API in `payload[10..11]` of the version report) or an IR kind: kind, format, size, CRC-32; the ACK says how the data may come and where to resume. See "Blob transfer and infrared from the remote" below |
| `0x41` | `RF_MSG_BLOB_CHUNK` | Both | A blob's chunk by index, up to 22 bytes (ACK'd, stop-and-wait); Hub to remote, the windowed OTA data frames may carry the blob instead |
| `0x42` | `RF_MSG_BLOB_END` | Both | End of a blob: the first 20 bytes of its SHA-256 (ACK'd); the receiver checks and installs it before the ACK |
| `0x43` | `RF_MSG_IR_PLAY` | Hub -> Remote | Send one code of the IR config from the remote's own emitter (ACK'd); only to remotes that report `RF_CAP_IR_TX` |
| `0x44` | `RF_MSG_PLUGIN_CTRL` | Both | Remote plugins: list, remove, set a theme by name, launch, stop, prompt; the remote's list and app state (ACK'd) |
| `0x45` | `RF_MSG_PLUGIN_DATA` | Both | Remote plugins: fragments of one gateway message between an app on the remote and the Hub (ACK'd) |
| `0x46` | `RF_MSG_DEVICE_CMD_ICONS` | Hub -> Remote | Icons and `icon_only`/`confirm` flags for up to 7 consecutive device-page entries (ACK'd, not a config chunk); only to remotes that report `RF_CAP9_DEVICE_ICONS` in `VERSION_REPORT` `payload[9]` |
| `0x47` | `RF_MSG_KEY_FEEDBACK` | Hub -> Remote | A key's long press fired: the remote gives a pulse of its vibration motor (issue #748). Sent once, no ACK; only to remotes that report `RF_CAP_KEY_FEEDBACK` |
| `0x4A` | `RF_MSG_STEP_STATE` | Hub -> Remote | The step a running activity switch is at, and its result (no ACK); only to remotes that report `RF_CAP9_STEP_STATE` in `VERSION_REPORT` `payload[9]` |
| `0x4B` | `RF_MSG_FIX_REQUEST` | Remote -> Hub | Help: the list of single fixes of the running activity, or one fix of it |
| `0x4C` | `RF_MSG_FIX_STATUS` | Hub -> Remote | Help: the list's entries, or what came of a fix (ACK'd except `heard`); sent only in reply to `RF_MSG_FIX_REQUEST` |

The remote sets no ACK request flag on `RF_MSG_BATTERY_STATUS`, `RF_MSG_REMOTE_CONFIG_BACKUP`, `RF_MSG_VERSION_REPORT`, `RF_MSG_UNIT_ID` and `RF_MSG_OTA_REQUEST`; the Hub answers each of them with `RF_MSG_ACK` all the same (not the first two while an RF OTA runs).

### 5.2 Key Payload Structures

#### `RF_MSG_VERSION_REPORT` (`0x1A`)
- `payload[0..2]`: Software version major, minor, patch
- `payload[3]`: Config version the remote holds
- `payload[4]`: Capabilities, a bit mask of `RF_CAP_*`. Older remotes send `0x00`.
  - `0x01` `RF_CAP_ACT_DEVICES`: understands `RF_MSG_ACT_DEVICES_CHUNK`
  - `0x02` `RF_CAP_LONG_NAMES`: understands `RF_MSG_NAME_TAIL_CHUNK`
  - `0x04` `RF_CAP_UNIT_ID`: sends `RF_MSG_UNIT_ID` after every version report
  - `0x08` `RF_CAP_DEVICE_CMDS`: stores and ACKs `RF_MSG_DEVICE_CMD_CHUNK` (device browsing); for
    such a remote a device command frame without an ACK fails the config push like any other frame
  - `0x10` `RF_CAP_SWITCH_START`: understands the switch start notice of `RF_MSG_ACTIVITY_SYNC`
    (`payload[24]` `0x02`)
  - `0x20` `RF_CAP_HELP_KEY`: understands Help keys in `RF_MSG_BUTTON_LIST_CHUNK` (`payload[24]` `0x04`)
  - `0x40` `RF_CAP_STREAM_PUSH`: takes a streamed config push (see `RF_MSG_CONFIG_END`)
  - `0x80` `RF_CAP_BUTTON_ICONS`: stores and ACKs `RF_MSG_BUTTON_ICON` (the icons of on-screen buttons)
- `payload[5]`: Capabilities, second byte (bits 8 to 15 of `RF_CAP_*`), since `payload[4]` is full. The frame is zero-filled, so a remote that predates the byte sends `0x00`; an older Hub does not read it.
  - `0x01` (`RF_CAP_SLEEP_TIMER`, `0x0100`): has the Sleep Timer screen: understands
    `RF_ATYPE_SLEEP_MENU` in `RF_MSG_BUTTON_LIST_CHUNK` (`payload[24]` `0x05`) and
    `RF_MSG_SLEEP_STATUS`
  - `0x02` (`RF_CAP_GESTURES`, `0x0200`): has the gesture screen and sends its keys (`RF_MSG_BUTTON_PRESS`, `0x0FF6`..`0x0FFA`). No push depends on it, though as any change of `caps` it raises the config version once when a remote first reports it (one push): the Hub keeps it (in `caps` of the version file) and shows it as `gestures` in `GET /api/rf/status`, where the web UI reads it to offer the gesture keys of a slot.
  - `0x04` (`RF_CAP_BUTTON_LAYOUT`, `0x0400`): reads the layout byte of `RF_MSG_BUTTON_ICON`
    (`payload[3]`: width, icon only, confirm) and `RF_MSG_CONFIRM_KEY`. The Hub then also sends
    `RF_MSG_BUTTON_ICON` for a button with layout flags and no icon.
  - `0x08` (`RF_CAP_ACT_UI_OPTS`, `0x0800`): understands `RF_MSG_ACT_FLAGS`, favourites
    (`RF_MSG_BUTTON_LIST_CHUNK` with `payload[2]` = `0x02`, `RF_CTYPE_FAVORITE`) and
    `RF_MSG_SETTINGS_PUSH` `payload[24]`; keeps up to 32 devices (`RF_MAX_DEVICES`) and reads the
    append bit of `RF_MSG_ACT_DEVICES_CHUNK`. A remote without it gets the first 16 devices
    (`RF_LEGACY_MAX_DEVICES`) and at most 16 indexes per activity, in one frame.
  - `0x10` (`RF_CAP_TIME64_KERNEL`, `0x1000`): the remote's running kernel has the 64-bit time
    system calls (release 5 or newer: the remote's Linux 6.18 system), so it can run a
    `v4-time64` `remote_ui` (docs/API.md 2.5). Taken from `uname` at each report, not from the
    build: a remote back on the stock 2.6.37 kernel never claims it. A Hub of platform
    `v4-time64` sends its remote image over RF only to a remote that reports it.
  - `0x20` (`RF_CAP_LONG_PRESS`, `0x2000`): remote sends `RF_CMD_FLAG_PRESS` / `RF_CMD_FLAG_HOLD` /
    `RF_CMD_FLAG_RELEASE` on held on-screen and favourite buttons and understands
    `RF_BTN_FLAG_HAS_LONG` / `RF_BTN_FLAG_HAS_DOUBLE` in `RF_MSG_BUTTON_ICON`.
  - `0x40` (`RF_CAP_KEY_ACK`, `0x4000`): remote supports `RF_SET_KEY_ACK_ENABLED` and sets
    `RF_FLAG_ACK_REQ` on `RF_MSG_BUTTON_PRESS` frames (with 1 retry after 45 ms timeout).
  - `0x80` (`RF_CAP_BUTTON_LABELS`, `0x8000`): accepts kind 2 of `RF_MSG_NAME_TAIL_CHUNK`,
    extending on-screen/favourite labels to 64 UTF-8 bytes plus NUL.

  The Hub stores these bytes and `payload[7]` as one 32-bit `caps` (bits 0 to 23).
- `payload[6]`: The shared C library of the remote's root file system (`RF_LIBC_ID`), sent only
  with the Linux 6.18 kernel (with `RF_CAP_TIME64_KERNEL`): uClibc-ng `1.0.N` is `N` (1 to 254),
  read from the link `/lib/libc.so.0` -> `libuClibc-<version>.so` when `/lib` also has
  `ld-uClibc.so.0` and `ld-uClibc.so.1` (root file systems from `build/build_rootfs6_remote.sh`).
  `0` (`RF_LIBC_NONE`): no such library, another one (the stock system's uClibc 0.9.30.1), or a
  remote that predates the byte (the frame is zero-filled). A `v4-time64` Hub sends the
  shared-library image `bin/arm/remote_ui-shared.ota.gz` (about 90 KB smaller) instead of
  `bin/arm/remote_ui.ota.gz` only when this byte equals the library its own release was built
  with (`HARMONY_REMOTE_LIBC_ID`, `ota_source.h`; both come from the same toolchain): the library
  has no symbol versions, and a shared-library build linked against a newer one may need a
  symbol an older one lacks. A version, not a capability bit, for that reason. The Hub keeps it
  in memory only: until the first report after a `hub_rf` start, a remote gets the static image.
- `payload[7]`: Capabilities, third byte (bits 16 to 23 of `RF_CAP_*`), since `payload[5]` is
  full and `payload[6]` is the library above. Remotes before navigation keys send 7 bytes, and the
  frame is zero-filled, so they read as `0x00`; this firmware sends 12 (`payload[9..11]` below).
  An older Hub does not read it.
  - `0x01` (`RF_CAP_IR_TX`, `0x010000`): sends IR from its own emitter: takes the IR blobs and
    `RF_MSG_IR_PLAY` ("Blob transfer and infrared from the remote").
  - `0x02` (`RF_CAP_UI_STATE`, `0x020000`): the remote stores and acknowledges `RF_MSG_UI_STATE`
    and draws the reported state of commands on its buttons and device rows.
  - `0x04` (`RF_CAP_HA_DEVICES`, `0x040000`): takes Home Assistant devices in the config push
    and sends their values (5.3).
  - `0x08`: reserved for a proposal not on main yet (avias8's Now Playing, #959); not
    to be used for anything else.
  - `0x10` (`RF_CAP_NAV_KEYS`, `0x100000`): takes navigation keys per activity
    (`RF_ACT_FLAG_NAV_KEYS` of `RF_MSG_ACT_FLAGS`) and the value `2` of `SETTINGS_PUSH`
    `payload[23]`. Only such a remote gets `2`.
  - `0x20` (`RF_CAP_KEY_FEEDBACK`, `0x200000`): understands `RF_MSG_KEY_FEEDBACK`.
  - `0x40` (`RF_CAP_IR_RX`, `0x400000`): learns IR with its own receiver and sends the code to
    the Hub (`RF_BLOB_KIND_IR_LEARNED`).
- `payload[8]`: belongs to another capability (see the table in 5.1), `0` for now.
- `payload[9]`: Capabilities, a second bit mask (`RF_CAP9_*`), kept apart as `caps9` (bits
  `0x02` and `0x08` of `payload[7]` are promised to #351 and #959). The frame is
  zero-filled, so an older remote sends `0x00`.
  - `0x01` (`RF_CAP9_DEVICE_ICONS`): stores and ACKs `RF_MSG_DEVICE_CMD_ICONS` (`0x46`): icons,
    `icon_only` and `confirm` of device-page entries. The Hub shows it as `device_icons` in
    `GET /api/rf/status`.
  - `0x02` (`RF_CAP9_STEP_STATE`): shows `RF_MSG_STEP_STATE` (`0x4A`) on its switch screen, and
    opens Help with the list of single fixes (`0x4B`, `0x4C`). No pushed data
    depends on it, so it raises no config version.
  - `0x08` (`RF_CAP9_HA_LIGHT_COLOR`): knows the state fields `color_temp` and `hue` of
    `RF_MSG_HA_DEVICE`. The Hub sends them to every remote with `RF_CAP_HA_DEVICES`; an older one
    keeps them as `0`, so the bit makes the Hub push again after its update (below).
  - `0x10` (`RF_CAP9_HA_OWN_ORDER`): keeps the flag `RF_HA_DEV_OWN_ORDER` of `RF_MSG_HA_DEVICE`. The
    Hub sends it to every remote with `RF_CAP_HA_DEVICES`; an older one does not store it, so this
    bit makes the Hub push again too.
  - `0x20` (`RF_CAP9_HA_CLIMATE`): knows a thermostat's target, a slider with a range, step and unit
    (`RF_MSG_HA_TEXT` `4`), and the state fields `mode` and `fan_mode`. To a remote without the bit
    the Hub sends such a slider as not sendable (`0xF`), since it would set the target by the percent,
    and no `4`. The bit makes the Hub push again too.
- `payload[10]`: the remote plugin (app) API the remote runs (`RF_REMOTE_PLUGIN_API`), `0` = none.
- `payload[11]`: the theme package API (`RF_REMOTE_THEME_API`), `0` = none. Both are `0` on the
  stock kernel (read from `uname` at each report, like `RF_CAP_TIME64_KERNEL`): the Hub offers
  such a remote neither themes nor apps. The Hub keeps them in memory only and shows them as
  `plugin_api` and `theme_api` in `GET /api/rf/status`. Versions, not capability bits: a newer
  API (more gateway calls, more theme fields) raises the number, and the Hub sends a package only
  to a remote whose number is at least the manifest's `api` (`theme_api` for a theme). Such a
  remote sends 12 bytes.

The remote sends this report when its link first comes up, every 24 hours, and before each full config request, so a Hub that restarted learns the capabilities before it builds the push. The Hub keeps them in `/data/harmony/remote_slot<N>_version.json` (`caps`, and `caps9` when it is not 0). A remote drops frame types it doesn't know without an ACK, so the Hub must not send newer frame types to a remote that doesn't report them. The config push depends on the capabilities (Warmup steps, Help keys, device-page icons, Home Assistant pages): when a known remote reports other capabilities (`caps`, or `RF_CAP9_DEVICE_ICONS`, `RF_CAP9_HA_LIGHT_COLOR`, `RF_CAP9_HA_OWN_ORDER` or `RF_CAP9_HA_CLIMATE` of `caps9`) with the current config version (an update, or `init.sh` falling back to `remote_ui.bak`), the Hub raises its config version, so the remote asks for a new push.

#### `RF_MSG_DEVICE_CMD_ICONS` (`0x46`, Hub -> Remote, ACK'd)
Sent only to remotes reporting `RF_CAP9_DEVICE_ICONS` (`0x01` in `VERSION_REPORT` `payload[9]`), and only for runs of consecutive entries that have an icon or a flag. Each frame follows the `RF_MSG_DEVICE_CMD_CHUNK` (`0x12`) frames of the entries it covers: the Hub sends a run when a later entry with an icon or a flag does not follow it directly, after its seventh entry, or at the end of the page, so the frame can come between the `0x12` frames of one device (for entries 0 to 6, after entry 7's `0x12`):
- `payload[0]`: device index (same as `0x12`, following the remote's `deviceOrder`)
- `payload[1]`: first command index
- `payload[2]`: count `n` (`1..7`); the remote ACKs and ignores a frame with `0` or more than 7
- `payload[3 + 3k .. 5 + 3k]`: entry `k`: `icon_id` little endian (stock id, or custom id with `0x8000` as in `0x32`), `flags` (`RF_BTN_FLAG_ICON_ONLY` `0x04`, `RF_BTN_FLAG_CONFIRM` `0x08`).

An entry's icon is its own `icon`, else the `icon` of the command it sends (the device and command it names, else the page's device; `commandId` before `command`). Not counted as a config chunk (`CONFIG_END` total unchanged). A `0x12` for an entry clears its stored `icon_id` and `flags`. The remote keeps them in its config file as `devices[].command_icons`, a list of `[cmd_idx, icon_id, flags]`.

#### `RF_MSG_KEY_FEEDBACK` (`0x47`)
- `payload[0]`: What happened: `0x01` (`RF_KEY_FEEDBACK_LONG`) the key's long press fired. A remote
  ignores a value it does not know.
- `payload[1..2]`: The key's code as in `RF_MSG_BUTTON_PRESS`, little endian; `0` for an on-screen
  button or a favourite

The Hub recognises long presses (docs/INPUT_MODEL.md), so only it knows when one fires. It sends the frame once, before the long press's action runs, without an ACK request: a pulse that comes late is worse than none. For the same reason it sends none when the key was let go before the Hub saw the long press (the action still runs), and none while an RF OTA runs. The remote answers with one pulse of the length of its Vibration setting (none when that is off).

#### `RF_MSG_UNIT_ID` (`0x31`)
- `payload[0]`: Length `n` of the id, at most 24 (`RF_UNIT_ID_MAX`); 0 when the remote has no id
- `payload[1..n]`: The remote's factory unit id as ASCII, read from the `unitid` record of its
  `mfg` partition (21 characters on current hardware, for example `20141001120000-000002`)
- `payload[24]` (`RF_UNIT_ID_SKIN_OFF`): The remote's skin id, read from the `skin` record of the
  same partition (stored as text, `0x64` on a Harmony Ultimate); 0 when the record is missing.
  Read only when `n` < 24. Older remotes pad this byte with 0, older Hubs ignore it.

Sent right after every `RF_MSG_VERSION_REPORT` (link up, every 24 hours, before a full config
request) by remotes that report `RF_CAP_UNIT_ID`; a remote whose partition has neither record
sends nothing. The Hub ACKs it, keeps the id and the skin in memory and in
`/data/harmony/remote_slot<N>_version.json` (`remote_id`, `skin`, rewritten only when they
changed), reports them as `slots[].remote_id`, `slots[].skin` and the product in
`slots[].model` / `slots[].model_name` of `GET /api/rf/status`, and clears them when the slot is
unpaired.

#### `RF_MSG_ACT_DEVICES_CHUNK` (`0x2B`)
One frame per activity, after the device list in a config push:
- `payload[0]`: Activity index, as in `RF_MSG_ACTIVITY_LIST_CHUNK`
- `payload[1]`: Activity count
- `payload[2]`: Device count `n` (at most 22); bit 7 (`0x80`) set: this frame appends to the list
  of the frame before (an activity with more than 22 devices gets a second frame with `0x80 | n`).
  Only remotes that report `RF_CAP_ACT_UI_OPTS` get the second frame; the others get at most 16
  indexes, all below 16, in one frame.
- `payload[3..3+n-1]`: Indexes into the device list of this push, from the activity's `deviceIds`,
  in the order the remote's card shows them: first the devices the activity's `deviceOrder` in the
  slot map names, then the rest in `deviceIds` order (docs/API.md 7.6)

#### `RF_MSG_ACT_FLAGS` (`0x35`)
Hub -> remote, one frame per activity (and `-1`) that has an option set or navigation keys, in the config push after
the button list; only to remotes that report `RF_CAP_ACT_UI_OPTS`:
- `payload[0..11]`: Activity id, NUL-padded
- `payload[12]`: `0x01` number pad off (`numpadDisabled` of the activity in the remote map),
  `0x02` favourites on (`favoritesEnabled`), `0x04` favourites drawn as icons only
  (`favoritesIconOnly`); bits 3..4 (`RF_ACT_START_PAGE_MASK`, `0x18`) the page the activity
  opens on (`startPage`, or the older `numpadFirst`): `0x00` its commands, `0x08` its number pad
  (`RF_ACT_START_NUMPAD`), `0x10` its favourites (`RF_ACT_START_FAVORITES`); `0x18` is reserved
  and opens the commands. A remote opens the commands when the page asked for is off (the pad
  turned off, favourites off or empty). A remote reads only the bits it knows: an older one
  ignores bits 3..4 and opens the activity's commands, so the Hub sends them to every remote with
  `RF_CAP_ACT_UI_OPTS`, with no capability bit of their own. `0x20` (`RF_ACT_FLAG_NAV_KEYS`): the
  frame carries the activity's navigation keys (`navKeys`; for `-1`, Off) in `payload[13..24]`
- `payload[13..24]`, with `0x20` only: six big-endian 16-bit RF key codes (the codes of
  `RF_MSG_BUTTON_PRESS`), in the order Up, Down, Left (previous page), Right (next page), Select,
  Back (`RF_NAV_ROLE_UP`..`RF_NAV_ROLE_BACK`); `0` for a role without a key. The frame is then 25
  bytes long. A remote whose software predates it ignores the bit and the bytes

#### `RF_MSG_CONFIRM_KEY` (`0x36`)
Hub -> remote, in the config push after `RF_MSG_ACT_FLAGS`; only to remotes that report
`RF_CAP_BUTTON_LAYOUT`. Entries for the keys with `"confirm"` in the remote map, two per frame:
- context `-1`: each key of the fallback entry with `"confirm": true`, once. The fallback entry is
  the one the Hub's key lookup falls back to: `-1`, else `default`, else the map's only activity
  (docs/API.md 7.6). The remote applies these in every activity that has no entry of its own for
  the code, and with no activity running.
- an activity id: each key the activity defines whose confirm differs from the fallback's: a
  confirm the fallback lacks, or `RF_CONFIRM_KEY_OFF` for a key it binds without confirm where the
  fallback asks.
- `d:<device id>`: each key of the device page (`devices` -> id) with `"confirm": true`. While the
  remote browses that device (its key presses name the device) only these entries count; keys that
  switch or stop activities keep the activity's entries. The Hub sends nothing for a home control
  key (`Ha1` to `Ha4`, the rocker) that the page leaves to the activity when that mapping has
  `"confirm": true`: the remote did not ask.

- `payload[0]`: Entries in this frame (1 or 2)
- `payload[1 + 12 k .. 9 + 12 k]`: Context of entry `k` (above), NUL-padded, at most 9 characters
- `payload[10 + 12 k]`: Flags: `0x01` `RF_CONFIRM_KEY_OFF` (no confirm in this context)
- `payload[11 + 12 k .. 12 + 12 k]`: Key code (`RF_MSG_BUTTON_PRESS` code), little endian. A key
  name the Hub gives several codes gets one entry per code: `Back` is `0x0225`, `0x0224` (the
  PrevChannel key) and `0x0046`.

A remote keeps 64 entries (`RF_CONFIRM_KEYS_MAX`); the Hub sends no more and logs how many it
left out. It sends a code once per context (`Back` and `PrevChannel` share `0x0224`), and a key's
codes all or none: past the limit no context gets only some of `Back`'s three.

The remote asks for a second press within 4 s ("Press again to confirm") before it sends such a
key, and drops the key-up of the first press. `OK` within those 4 s confirms it too: the remote
sends the pending key, not `OK`'s own action. Confirm Switch (`payload[8]` of
`RF_MSG_SETTINGS_PUSH`) covers only taps on the activity list.

#### `RF_MSG_NAME_TAIL_CHUNK` (`0x2C`)
Follows an `RF_MSG_ACTIVITY_LIST_CHUNK` or `RF_MSG_DEVICE_LIST_CHUNK` whose name didn't fit, one frame per 22 bytes of the rest of the name. Names are up to 39 bytes (`RF_NAME_SIZE`); older remotes keep the part in the list chunk.
- `payload[0]`: `0` activity, `1` device, `2` on-screen button/favourite label
- `payload[1]`: Activity, device or button-list index
- `payload[2]`: Offset of this part in the name
- `payload[3..24]`: Name bytes, NUL-padded

Kinds 0/1 require `RF_CAP_LONG_NAMES`. Kind 2 requires `RF_CAP_BUTTON_LABELS`; its
first offset is zero, replacing the unchanged 12-byte base label, and subsequent offsets
advance by 22. Hard-key labels and fragments leaving a gap are rejected. Labels are bounded
to 64 UTF-8 bytes; activity/device names to 39. Final truncation keeps whole code points,
while fragments can split a code point and are reassembled before display. Older remotes
receive only the original base label.

#### Help: `RF_MSG_HELP_REQUEST` (`0x2D`), `RF_MSG_HELP_STATUS` (`0x2E`), `RF_MSG_HELP_ANSWER` (`0x2F`)
Help re-sends the running activity's commands except power toggles, then asks about each device whose only power command is a toggle and whose power state the Hub does not know (`docs/API.md` 4.11; the frames are unchanged). The Hub sends `RF_MSG_HELP_STATUS` only to a remote that asked, so no capability bit is needed.

1. The remote sends `RF_MSG_HELP_REQUEST` and repeats it every 2 s, up to 3 times, until it gets "started".
2. hub_rf calls `POST /api/activity/help` on the daemon and replies "started", or "busy" or "failed".
3. When the daemon has sent the commands (`GET /api/activity` reports `busy` and `sending` false, at most 120 s), hub_rf sends one question per toggle device, or "no questions".
4. For each question the remote sends `RF_MSG_HELP_ANSWER`; hub_rf calls `POST /api/activity/help/answer`, which sends the toggle when the answer is "off".

`RF_MSG_HELP_REQUEST`:
- `payload[0..11]`: Activity ID, NUL-padded

`RF_MSG_HELP_STATUS`:
- `payload[0]`: `0x00` question, `0x01` started (re-sending), `0x02` busy (another activity change is running), `0x03` failed (activity not running, or Hub error), `0x04` no questions (commands re-sent, no toggle devices)
- For a question:
  - `payload[1]`: Question index
  - `payload[2]`: Question count
  - `payload[3..10]`: Device ID, NUL-padded
  - `payload[11..24]`: First 14 bytes of the device name; the remote shows the full name from its device list when it has the ID

`RF_MSG_HELP_ANSWER`:
- `payload[0]`: `1` the device is on, `0` it is off
- `payload[1..8]`: Device ID, NUL-padded

#### Single fixes of Help: `RF_MSG_FIX_REQUEST` (`0x4B`), `RF_MSG_FIX_STATUS` (`0x4C`)
The remote's Help opens on the list of `GET /api/activity/help` (`docs/API.md` 4.11): per device of the running activity its power and its input, each with what the device's state says. "Everything", the first row, is the Help of `0x2D` to `0x2F` above, which is unchanged.

1. The remote sends `RF_MSG_FIX_REQUEST` with a number of its own. hub_rf answers `heard` at once; without it the remote sends the request again after 600 ms, with the same number, 3 times in all.
2. For a list, hub_rf reads `GET /api/activity/help` and sends one `entry` per fix, each ACK'd; an `input` frame goes before the entry it belongs to. The remote shows the list when all entries are there, or 1.5 s after the last one that came.
3. For a fix, hub_rf calls `POST /api/activity/help/fix` with the activity of the request, so nothing is sent when the Hub has left it, and sends `sent`, `busy`, `failed` or `no answer`. A power fix is `sent` when the Hub has stopped sending, at most 20 s later, and earlier when another request waits. The remote shows the result in the row and asks for the list again 2 s later. After `no answer`, or when nothing comes within 30 s, the fix may have gone out: the remote shows that the Hub does not answer, and sends no other fix before that list, with the state of the devices, is there.
4. hub_rf runs a fix once per number: the same request within 30 s of its result gets that result again, so a lost answer never sends a power toggle twice.
5. Without `heard` (an older Hub drops the frame like any unknown type) the remote starts the Help of `0x2D` by itself. A Hub that did answer leaves the choice to the user: when its list fails, does not come within 6 s or is empty, the remote shows "Everything" alone, with a line that the list could not be loaded unless it is empty. A list that was shown stays when a later one does not come, but not after `no answer`.
6. The remote closes the list when its screen goes off, so the key that lights the screen again goes to the activity, and after 30 s without a key and without an open request. A key repeat of OK counts for nothing.

A fix is a command the Hub starts: when it is bound to "RF remote" (`0x80`), it goes out with `RF_MSG_IR_PLAY` from the remote that started the activity, which need not be the one whose Help asked.

hub_rf works on one request at a time, on its own thread. One request of each remote waits, and they are served in turn; a newer one of the same remote takes the place of the one that waits. It answers `failed` when the activity in the request is not the running one, and when an ID in it has another character than letters, digits, `-` and `_`.

`RF_MSG_FIX_REQUEST`:
- `payload[0]`: `0x00` the list, `0x01` fix the power, `0x02` fix the input
- `payload[1..12]`: Activity ID, NUL-padded
- `payload[13..20]`: Device ID, NUL-padded (zero for the list)
- `payload[21]`: the request's number

`RF_MSG_FIX_STATUS`:
- `payload[0]`: `0x01` heard (not ACK'd), `0x02` busy (another activity change is running), `0x03` failed (not sent, or no list), `0x04` sent, `0x05` no answer (the daemon did not answer within 8 s: the fix may have gone out), `0x10` entry, `0x11` input
- `payload[1]`: the number of the request it answers; the remote leaves out any other
- For an entry:
  - `payload[2]`: Index
  - `payload[3]`: Count, at most 32 (`0`: no fix to offer)
  - `payload[4]`: `0x01` an input fix (else a power fix), `0x02` needed, `0x04` not needed (shown dimmed, still offered); neither: the state is not known
  - `payload[5..12]`: Device ID, NUL-padded. A device with a longer ID, or one with another character than letters, digits, `-` and `_`, is left out
  - `payload[13..24]`: a power fix: first 12 bytes of the device name (the remote shows the full name from its device list when it has the ID; that list holds the first 4 bytes of an ID, which is enough when one device alone has them); an input fix: first 12 bytes of the input wanted
- For an input, sent only when it is known and not the one wanted:
  - `payload[2]`: Index of the entry
  - `payload[3..24]`: the input the device is on

Texts are cut on a character.

#### Sleep Timer: `RF_MSG_SLEEP_REQUEST` (`0x33`), `RF_MSG_SLEEP_STATUS` (`0x34`)
The Hub's sleep timer (issue #338) powers off the running activity when it runs out. The remote's
Sleep Timer screen shows its state, the durations and Cancel:

1. When the screen opens, the remote sends `RF_MSG_SLEEP_REQUEST` with `RF_SLEEP_QUERY`, and
   repeats it every 2 s, up to 3 times, until a status comes.
2. hub_rf asks the daemon (`GET /api/sleep-timer`, on its own thread) and replies with
   `RF_MSG_SLEEP_STATUS`.
3. A picked duration or Cancel is one more `RF_MSG_SLEEP_REQUEST` with the minutes (`0` =
   cancel), repeated the same way; hub_rf calls `POST /api/sleep-timer` with the minutes and the
   activity the screen showed, and replies with the new state. When the Hub has left that activity
   meanwhile (someone switched it from the web UI or another remote), the daemon refuses and the
   reply says so (`0x04`), so a stale screen never times another activity.

Each reply carries `RF_SLEEP_REPLY` and the minutes of the request it answers; the remote takes
as its answer only the reply to the request it waits for, and treats every other status (the
unasked state below, a reply to an earlier request) as an update of the state shown.

hub_rf answers from a short-lived thread, acknowledged. A request it refuses at once (minutes out
of range, no thread) is answered from the RF receive thread without an ACK request, since that
thread could not receive the ACK.

The Hub also sends `RF_MSG_SLEEP_STATUS` unasked, so a remote can show that a timer runs (a
stopwatch in its status bar) whoever set it (web UI, MQTT, another remote) and clear it when the
timer is cancelled or runs out. The daemon writes `/tmp/sleep_timer` (`<end> <activity>`, the
end in `CLOCK_MONOTONIC` seconds, which a wall-clock step such as the first SNTP sync after boot
does not move) while a timer runs and removes it when none does; hub_rf reads it every 200 ms and sends
each change to every slot whose remote reports `RF_CAP_SLEEP_TIMER`, acknowledged, up to 3
times. A remote that does not acknowledge (asleep) gets the state again the next time it is
heard (a key press, `RF_MSG_SYNC_REQUEST`); after its `RF_MSG_VERSION_REPORT` (a restart) it gets
a running timer again. When hub_rf starts, what a remote shows is not known (it may keep the icon
of a timer lost in a Hub restart), so each remote gets the state once, "no timer" too. The remote
keeps the end in wall-clock time and drops the icon itself when it is reached.

`RF_MSG_SLEEP_REQUEST`:
- `payload[0..1]`: Minutes, little endian: `1`..`240` start the timer (or replace its deadline),
  `0` cancels it, `0xFFFF` (`RF_SLEEP_QUERY`) only asks for the state
- `payload[2..13]`: The activity ID the remote shows, NUL-padded; a start is refused (`0x04`)
  when the Hub is no longer in, or going to, that activity

`RF_MSG_SLEEP_STATUS`:
- `payload[0]`: `0x00` no timer runs, `0x01` a timer runs, `0x02` refused: no activity runs (or it
  is being stopped), `0x03` the Hub failed, `0x04` refused: the Hub left the activity the remote
  showed (`RF_SLEEP_OTHER_ACTIVITY`)
- `payload[1..2]`: Minutes left while a timer runs, little endian, rounded up
- `payload[3]`: `0x01` (`RF_SLEEP_REPLY`) when this answers a request, `0x00` when the Hub sends the
  state unasked
- `payload[4..5]`: The minutes of the request it answers, little endian (`0xFFFF` for a state
  request); `0` when unasked

#### `RF_MSG_UI_STATE` (`0x37`)
Home Assistant or a plugin reports the state of single commands of a device (`docs/API.md` 13.4, `commands`);
the daemon writes them to `/tmp/cmd_state` (one line a command: device, power code, level, name),
and hub_rf (`rf_cmdstate.c`) draws them on the remotes:

- The config push records, per slot, which on-screen or favourite button entry and which device
  page row sends which command of a device with `"stateSource"` `ha` or `plugin` (the "targets"): at most
  256, the buttons and favourites first, then the rows. A button that sends one option of a select (a
  text `value`) has none. It keeps them on flash (`/data/harmony/rf_ui_targets_<slot>.txt`) with the config version, so they hold
  after a Hub restart while the remote keeps that config; they go when the remote is unpaired.
- hub_rf looks at the state file every 200 ms and sends each change, acknowledged (3 tries), to every
  slot whose remote reports `RF_CAP_UI_STATE` and holds that config version. A remote that does not
  acknowledge gets what it missed the next time it is heard; a restarted one gets all of it. A new
  config draws nothing until its states are sent. A value sent without an ACK may have been drawn
  all the same, so the next value for it always goes out, also one equal to the last acknowledged.
- Nothing is sent while a config push, a remote plugin transfer or an OTA runs; the changes wait for its
  end. After a push that failed all values go again.

Payload:
- `payload[0]`: the config version the indexes belong to; the remote drops a frame of another
  version (it ACKs it all the same). While a push runs it drops every frame without an ACK, so the
  Hub keeps the values as not delivered.
- `payload[1]`: item count, 1..4.
- then 5 bytes an item: kind (`0x01` button entry: `a` = `payload[0]` of its
  `RF_MSG_BUTTON_LIST_CHUNK`, `b` = 0; `0x02` device row: `a` = device index, `b` = command
  index, as in `RF_MSG_DEVICE_CMD_CHUNK`), `a`, `b`, state (`0x00` unknown: nothing drawn,
  `0x01` off, `0x02` on), level (0..100, `0xFF` none).

The remote draws on: an amber strip at the left edge and an amber dot in the top right corner,
with the level left of the dot on full-width buttons and device rows; off: a hollow dot.

#### `RF_MSG_SETTINGS_PUSH` (`0x0E`)
Hub -> remote, 25 bytes, ACK'd; built by `rf_build_settings_push()` (`rf_sync.c`) and read by
`remote_rf_sync.c`:
- `payload[0]`: Display Brightness (1–5)
- `payload[1]`: Touchscreen Enabled (`1` on, `0` off)
- `payload[2]`: Gyro/Tilt Wake Enabled (`1` on, `0` off)
- `payload[3..4]`: Screen Timeout in seconds, 16-bit big-endian (`payload[3]` high byte); the remote clamps it to 5..600
- `payload[5..6]`: Nav Toggle Key of older firmware (little-endian); the current remote ignores it
- `payload[7]`: Nav Toggle Mode of older firmware; ignored
- `payload[8]`: Activity Switch Confirmation (`1` Prompt, `0` Instant)
- `payload[9]`: Touch Sensitivity (`1` Low, `2` Normal, `3` High)
- `payload[10]`: Remote Mode, always `0` (activity mode; direct mode was removed)
- `payload[11]`: Gyro Sample Rate in Hz (`10`, `25`, `50`, `100`)
- `payload[12]`: Button Backlight Mode (`0` Off, `1` On, `2` Night)
- `payload[13]`: Night Start Hour (`0` to `23`)
- `payload[14]`: Night End Hour (`0` to `23`)
- `payload[15]`: USB Ethernet flag of older firmware; the current remote ignores it (USB Ethernet starts by itself on USB power)
- `payload[16]`: Config Version counter
- `payload[17]`: No-Screen Mode (`1` on, `0` off)
- `payload[18]`: Capacitive Buttons (`1` enabled, `2` disabled)
- `payload[19]`: Debug Logging (`1` on, `2` off)
- `payload[20]`: Language (`0` en, `1` de, `2` fr, `3` nl, `4` es, `5` it, `6` he)
- `payload[21]`: Theme (`1` classic, `2` dark, `3` light, `4` colourful, `5` aurora, `6` dusk, `7` tide). Zero and unknown IDs keep the remote's choice, and so does the ID of a theme the remote does not have (Dark and Light are catalog packages).
- `payload[22]`: Home layout (`1` the theme's, `2` list, `3` grid, `4` carousel; `0` keeps the remote's choice)
- `payload[23]`: Navigation keys (`RF_NAV_KEYS_*`): `0` none, `1` the default keys in every
  activity (the former Physical Button Nav switch), `2` per activity, from `RF_MSG_ACT_FLAGS`. The
  Hub sends `2` when the slot's map has `navKeys` and the remote reports `RF_CAP_NAV_KEYS`, else
  `0`. A remote whose software predates `2` reads any value other than `0` as the switch on, which
  would give the default keys to the screen in every activity: it gets `0`, and sends its keys to
  the Hub as before until it is updated
- `payload[24]`: Font Size (bits 0..1: `0` Normal, `1` Large, `2` Extra Large), Number Pad off
  (bit 2, `0x04` `RF_SET_NUMPAD_DISABLED`), Key Delivery ACK (bit 3, `0x08`
  `RF_SET_KEY_ACK_ENABLED`: `1` asks `RF_CAP_KEY_ACK` remotes to set `RF_FLAG_ACK_REQ` and retry
  once on `RF_MSG_BUTTON_PRESS`), and `0x80` (`RF_SET_UI_OPTS_VALID`), which a Hub that sends the
  byte always sets. From an older Hub the byte is `0`, and the remote keeps its own Font Size and
  Number Pad. Remotes without `RF_CAP_ACT_UI_OPTS` ignore it.

#### `RF_MSG_REMOTE_CONFIG_BACKUP` (`0x19`)
Remote -> Hub, 24 bytes (23 from older remotes), sent without the ACK request flag (the Hub ACKs it all the same, except
during an RF OTA); built by `send_remote_config_backup_rf()` (`remote_rf.c`) and read by
`save_remote_config_backup()` (`rf_sync.c`). The remote sends it after every saved settings change
while the link is up, also one applied from a settings push, and when the Hub asks with
`RF_MSG_CONFIG_PULL_REQ`. A different order from the push:
- `payload[0]`: Display Brightness (1–5)
- `payload[1]`: Screen Timeout low byte (seconds); `payload[16]` is the high byte
- `payload[2]`: Touchscreen Enabled (`1`/`0`)
- `payload[3..5]`: Nav toggle key and mode of older firmware, sent as `0`
- `payload[6]`: `1` while the remote is on USB power (USB Ethernet up), else `0`
- `payload[7]`: Activity Switch Confirmation (`1` Prompt, `0` Instant)
- `payload[8]`: Config Version counter
- `payload[9]`: Touch Sensitivity (`1` to `3`)
- `payload[10]`: Remote Mode, always `0`
- `payload[11]`: Gyro/Tilt Wake Enabled (`1`/`0`)
- `payload[12]`: Gyro Sample Rate in Hz
- `payload[13]`: Button Backlight Mode (`0` Off, `1` On, `2` Night)
- `payload[14]`: Night Start Hour; `payload[15]`: Night End Hour
- `payload[16]`: Screen Timeout high byte
- `payload[17]`: Capacitive Buttons (`1`/`0`)
- `payload[18]`: always `0` (the debug logging setting is not reported)
- `payload[19]`: Language (as in the push)
- `payload[20]`: Theme id (as in the push; `0` for a theme with no id)
- `payload[21]`: Home layout (as in the push)
- `payload[22]`: Navigation keys, as `payload[23]` of the push. A remote still at `1` (the former
  switch, kept from its own settings) makes the Hub give the default keys to every activity of a
  map that has none
- `payload[23]`: Font Size and Number Pad off, as bits 0..2 of `payload[24]` of the push (no
  `0x80`); the frame is 24 bytes from remotes that report `RF_CAP_ACT_UI_OPTS`, and the Hub
  reads the byte only from those

#### `RF_MSG_SYNC_REQUEST` (`0x17`)
- Remote sends every 800ms while screen is active:
  - `payload[0]`: `0x01` for quick state sync (Activity + Time), `0x02` for full config sync.

#### `RF_MSG_ACTIVITY_SYNC` (`0x0A`)
- Hub broadcasts upon activity change or sync query:
  - ID of 1 or 2 characters, or `"-1"` for PowerOff: `payload[0..2]` ID, `payload[3..23]` name (21 bytes).
  - Longer ID (e.g. `"12345678"`): `payload[0..9]` ID (10 bytes), `payload[10..23]` name (14 bytes).
  - `payload[24]`: `0x00` `RF_ACT_SYNC_COMPLETE` = the activity runs (a switch ended), `0x01` `RF_ACT_SYNC_QUERY` = answer to a `RF_MSG_SYNC_REQUEST` (catch-up, no switch overlay), `0x02` `RF_ACT_SYNC_STARTING` = the Hub started a switch to this activity, `0x03` `RF_ACT_SYNC_QUERY_SWITCHING` = answer to a `RF_MSG_SYNC_REQUEST` while a switch to this activity runs.
- hub_rf polls the activity state every 200 ms. When a switch starts it sends `0x02` with the target (from `/tmp/activity_target`), only to remotes that report `RF_CAP_SWITCH_START`: an older remote would take it for the end. When the switch ends it sends `0x00` with the running activity, also when that is the old one (the switch failed). It answers a sync query during a switch with `0x03` and the target, again only to remotes that report `RF_CAP_SWITCH_START`; older remotes get `0x01` with the running activity. `GET /api/rf/sync` sends nothing during a switch (its end notice follows).
- The remote opens the activity's screen (or home for `"-1"`) only while it shows home or an activity screen. In Settings, pairing or the device browser it records the new activity and keeps the page; the activity is there when the user goes back. A switch started on the remote itself always ends on its target screen.
- Switch screen: `0x02` opens it on home and activity screens (or keeps the one the remote opened for its own switch). `0x03` does the same (a remote that woke or restarted during the switch). After a `0x02`, the next `0x00` or `0x01` closes it, whatever activity it names: the Hub answers `0x03` while the switch runs, so a `0x01` means it is over, also when the end notice was lost (the remote asks every 800 ms while the screen is on). The remote's own estimate closes it only 10 s after the estimated end, and not while the last `0x02` or `0x03` is less than 10 s old. The Hub reads its state and then sends the answer, so a notice can go out in between: the remote ignores a `0x01` or `0x03` that answers a query sent before the last `0x00` or `0x02` arrived. A `0x03` received with the screen off (a wake for an alarm) opens no switch screen; the first query with the screen on does. Without a `0x02` (older Hub) the screen closes on the `0x00` of its target or 400 ms after the estimate, as before. Once a Hub sent `0x02`, a `0x00` for a switch the remote did not show opens no switch screen (that switch is over).

#### `RF_MSG_STEP_STATE` (`0x4A`, Hub -> Remote, not ACK'd)
What a switch is doing, for the switch screen. It never opens, holds or closes that screen: `RF_MSG_ACTIVITY_SYNC` and the remote's time limits do, whether or not these frames arrive.
- `payload[0]`: `0x00` a wait between commands, `0x01` waiting (sent, its result is waited for, or it is sent again), `0x02` sent, `0x03` acknowledged, `0x04` verified, `0x05` skipped, `0x06` failed, `0x07` failed and the Hub waits for an answer, which the user gives in an app. A remote shows a value it does not know as sent.
- `payload[1]`: which switch: the low byte of `rf_crc16()` over the target activity's ID (its first 10 characters, `"-1"` for a power off). The remote leaves out a step of a switch it does not show.
- `payload[2]`: the step's number, from 1; numbers can jump, also over the branch of an `If` step (`docs/API.md` 4.6c) that does not run
- `payload[3]`: the number of steps, both at most 255
- `payload[4]`: why: `0x00` nothing to say, `0x01` already on, `0x02` already off, `0x03` already set (the input), `0x04` no answer, `0x05` not connected, `0x06` refused, `0x07` not confirmed (the device's state says otherwise). A code, so the remote shows it in its language.
- `payload[5..12]`: Device ID, NUL-padded (first 8 bytes)
- `payload[13..24]`: Command name, NUL-padded, cut to 12 bytes on a character

An `If` step that waits for a state is `0x01` with the device it waits for (the first one, when it waits for several) and no command; one that has decided is `0x00` without a device.

The step goes by its name, not by its place in the list of `RF_MSG_STEP_LIST_CHUNK`: that list has the start steps of an activity alone, and a switch also stops devices, powers them and waits for them.

hub_daemon writes the step to `/tmp/activity_step` (in RAM), and hub_rf reads it in the same 200 ms loop as the activity state, only while a switch runs. These frames give way to everything else:
- one frame per change and only for the newest step; steps that came and went between two looks are left out, except the last one that failed, which goes first;
- the newest step once more after every `0x03` answer to the remote's `RF_MSG_SYNC_REQUEST`, for a frame that was lost and for a remote that wakes up (one in its cradle also asks with the screen off); the last failure goes with it once;
- only to a remote heard in the last 2 to 3 seconds with its link up, never during a config push, a plugin transfer or the push of a remote's IR config (`0x40`..`0x42`);
- the last failure goes once more before the end notice, and before the `0x01` answer to a query that comes between the end of the switch and that notice: both close the switch screen.

The remote shows its own estimate, as before, until the first of these frames comes. It keeps the last failure in sight during the switch and names it once more after the end.

#### `RF_MSG_TIME_SYNC` (`0x10`)
- Hub transmits time and timezone configuration:
  - `payload[0..3]`: Epoch timestamp (32-bit unsigned little-endian).
  - `payload[4]`: Timezone string length (`tz_len` <= 14).
  - `payload[5..18]`: Timezone prefix string (e.g. `"CET-1CEST"`, `"EST5EDT"`, `"IST-2IDT"`, up to 14 bytes). The remote expands the prefix to the full POSIX string with accurate Daylight Saving Time transition rules.
  - `payload[19]`: Update notification flags (`uflags`: bit 0 = the Hub's config version differs from the one the remote reported, bit 1 = OTA available). The remote uses bit 1 and compares the config version in `payload[20]` itself.
  - `payload[20]`: Config version number.
  - `payload[21..24]`: Hub's 4-byte RF address.
- The Hub sends it in answer to a quick `RF_MSG_SYNC_REQUEST`, but only when 300 s have passed since the last one to that slot or when anything after the time changed (timezone, flags, config version, Hub address). The frame asks for no ACK.

#### `RF_MSG_ACTIVITY_LIST_CHUNK` (`0x0B`)
- `payload[0]`: Activity index; `payload[1]`: activity count.
- `payload[2]`: Legacy icon type, `1`..`27` = `watchtv`, `movie`, `music`, `game`, `ps`, `xbox`, `switch`, `shield`, `apple`, `roku`, `firetv`, `pc`, `smarttv`, `sonos`, `receiver`, `light`, `power`, `projector`, `bluray`, `satellite`, `soundbar`, `hifi`, `netflix`, `night`, `fireplace`, `sunrise`, `fan` (`rf_activity_icon_keyword()` in `rf_proto.h`). The remote draws its own icon for each keyword.
- `payload[3..22]`: Activity ID and name: a 1–2 character ID leaves 17 bytes for the name, a longer ID 12. `RF_MSG_NAME_TAIL_CHUNK` carries the rest.
  - ID of 1 or 2 characters: `payload[3..5]` ID (NUL-terminated), `payload[6..22]` name.
  - Longer ID: `payload[3..10]` ID (8 bytes; a longer ID is cut to 8 characters in this frame), `payload[11..22]` name.
- `payload[23..24]`: 16-bit Icon ID (little-endian):
  - `0x0001` .. `0x7FFF`: Stock icon index into canonical stock asset table (`/opt/luadraws/appscommon/asset/...`).
  - `0x8001` .. `0xFFFF`: Custom user icon index (`/data/assets/custom/{icon_id}.png`), wirelessly synced over RF.
  - `0x0000`: Fallback to legacy keyword from `payload[2]`.

#### `RF_MSG_DEVICE_LIST_CHUNK` (`0x0C`)
- Hub transmits list of Hub devices during config push (ACK'd), in this remote's order: first
  the devices the slot map's `deviceOrder` names, then the others in `devices.json` order
  (docs/API.md 7.6). Every index into the device list in the same push (`RF_MSG_ACT_DEVICES_CHUNK`,
  `RF_MSG_DEVICE_CMD_CHUNK`, a `Warmup` step, and `RF_MSG_HA_DEVICE` and `RF_MSG_HA_TEXT` of 5.3)
  refers to this order; frames from the remote name devices by id, so the order needs nothing of
  the remote.
  - `payload[0]`: Device 0-based index.
  - `payload[1]`: Total device count.
  - `payload[2]`: Legacy icon type, `1`..`27` (`< 0x20`), matching activity icon types or `0` for fallback (`payload[2] >= 0x20` starts legacy 4-byte ID).
  - `payload[3..6]`: Shortened device ID string (null-terminated, up to 4 bytes).
  - `payload[7..22]`: Friendly device name string (null-terminated, up to 16 bytes). `RF_MSG_NAME_TAIL_CHUNK` carries the rest.
  - `payload[23..24]`: 16-bit Icon ID (little-endian):
    - `0x0001` .. `0x7FFF`: Stock icon index into canonical stock asset table (`/opt/luadraws/appscommon/asset/...`).
    - `0x8001` .. `0xFFFF`: Custom user icon index (`/data/assets/custom/{icon_id}.png`), wirelessly synced over RF.
    - `0x0000`: Fallback to legacy keyword from `payload[2]`.

#### `RF_MSG_BUTTON_PRESS` (`0x14`)
- Remote transmits on key events:
  - `payload[0..1]`: 16-bit Linux input event key code (big-endian). The gesture screen of the touch remotes sends `0x0FF6` `SwipeUp`, `0x0FF7` `SwipeDown`, `0x0FF8` `SwipeLeft`, `0x0FF9` `SwipeRight` and `0x0FFA` `Tap` (`RF_KEY_SWIPE_*`, `RF_KEY_TAP`): a swipe's press when the finger has moved far enough, its hold frames while the finger stays, its release when the finger lifts; a tap's press and release together.
  - `payload[2]`: State (`0x01` press, `0x02` hold, `0x00` release). While the key is down a hold follows the press after 300 ms and then every 300 ms: the Hub repeats a held infrared command by itself and stops when no hold arrived for 600 ms.
  - `payload[3..18]`: Short button name string (up to 16 chars).
  - `payload[19]`: Key event counter. The remote numbers every key frame it sends (press, hold and release alike): `1`..`255`, then `1` again. `0` means the remote does not count (older remotes). The counter starts at `1` when `remote_ui` starts and is not reset by a resume from suspend.
  - `payload[20..24]`: Device context ID string (up to 4 chars + NUL) when the remote is browsing a device in the Hub Device Browser view (`VIEW_DEVICE_BROWSER`). Hub routes physical buttons to this device or falls back to matching command names. When not browsing a device, bytes 20..24 are zeroed.

- Key frames are sent once: the Hub does not acknowledge them and the remote does not resend them. A lost press is a key that does nothing, a lost release leaves the key down.
- The counter only measures that loss. For each slot the Hub compares the number of a key frame with the one before it and adds the numbers in between (over the ring `1`..`255`) to `key_events_lost` in the RF status (`GET /api/rf/status`, `slots[].link`), with one log line per gap: `[!] RF key events lost: slot 1, 2 missing before #57 (release DirectionRight)`. The first key frame after `hub_rf` starts only sets the reference.
- A remote that restarted counts from `1` again. After a version report, a unit id frame or a link-up report from the CC2544, the Hub takes the next key frame `#n` as the restarted counter (`n - 1` frames missing, none for `#1`) when that is the smaller gap. Without such a hint a counter that goes back is counted as a gap around the ring. The same number twice in a row is logged as a frame received twice, not as a loss (`#1` twice with such a hint in between is a restart).
- The Hub also sorts the missing frames by what the frames around the gap show: a hold or release of a key whose press it did not see (`key_lost_press`), a key frame while the key before it is still down (`key_lost_release`), and the rest, holds or frames it cannot tell (`key_lost_other`). Only the last key that went down is tracked per slot.
- A frame with counter `0` is not measured at all. A Hub without the counter ignores the byte.

#### `RF_MSG_CONFIG_END` (`0x0F`) and the config push
- `payload[0]`: `0x00` clear (opens the push), `0x01` complete (closes it).
- `payload[1]`: Config version being pushed.
- `payload[2..3]` (clear only): Number of chunk frames (`0x0B`, `0x0C`, `0x0D`, `0x11`, `0x12`, and `0x3A`, `0x3B` for a remote that reports `RF_CAP_HA_DEVICES`) that follow, 16-bit little-endian. `0` from Hubs that do not send it; the remote then shows no progress total.
- A push is: clear, the chunk frames and `RF_MSG_SETTINGS_PUSH`, then complete. Every frame requests an ACK and is sent at most 3 times, with 300 ms to wait for the ACK each time. The Hub stops pushing to a slot at the first frame that slot never ACKs, so a remote never receives complete for a partial config.
- **Streamed push** (remotes that report `RF_CAP_STREAM_PUSH`): the clear carries `payload[4]` = `1`
  and is ACKed as above. Then both radios switch to `RF_PM_TRANSFER` (the remote after it sent
  the ACK), and the Hub sends the rest of the push, complete included, without waiting.
  - Each frame carries `RF_FLAG_STREAM` (`flags` bit `0x04`). The low nibble of `hdr_flag` is the
    frame's index in the push, mod 16.
  - Every 4th frame, the last one, and the 15th in flight carry `RF_FLAG_ACK_REQ`. The remote
    answers with an `RF_MSG_ACK` whose `payload[2..3]` is the count of frames it took in order and
    `payload[4]` = `0xF2` (`RF_PUSH_STREAMED`). The frame handlers' own ACKs are not sent.
  - The remote takes a frame only when it is the next in order. The Hub keeps at most 15 frames in
    flight (the 4-bit index) and sends from the remote's count again when it has not grown for 100 ms
    (go-back-N). It gives up after 10 s without progress.
  - The Hub sends 2 ms apart. In `RF_PM_ACTIVE` the remote gets a Hub frame
    only with the ACK of one it sends, which held the stop-and-wait push to about 7 frames a second.
  - Both radios go back to `RF_PM_ACTIVE` at the end. The Hub does this when the remote has every
    frame or the push fails; the remote does it 3 s after the last stream frame. Until then it still
    answers a resend after its last ACK was lost.
- Limits of a push: 24 activities (`RF_MAX_ACTIVITIES`; an older remote keeps the first 16), 32 devices (`RF_MAX_DEVICES`; 16 to a remote without `RF_CAP_ACT_UI_OPTS`), 15 start/stop and Help keys plus 24 Sleep Timer keys (`RF_BUTTON_TRIGGERS_MAX`, `RF_SLEEP_TRIGGERS_MAX`; an older remote keeps only 15 of these keys, so it drops the Sleep Timer keys first), 16 devices per activity, 255 commands per device, 255 button entries (`RF_BUTTON_LIST_MAX`), 64 steps. A device ID longer than 4 characters is cut to 4 in the device list, so the remote's device pages cannot address that device. Home Assistant devices come after the others and fill only the room they leave (5.3).
- A chunk frame that arrives without a clear opens a sync by itself (with no total, so the 30 s limit below applies) and is stored and ACKed like any other. A complete that arrives outside a sync is ACKed only when it carries the version the remote already holds (a resend after a lost ACK); with another version it is ignored and not ACKed. The remote applies the config and adopts the version on complete.
- If no frame arrives for 15 s (30 s when the clear carried no total), the remote abandons the push and restores its last complete config. It then waits 10 s (3 s when it has no config yet) before requesting a full sync on its own again.

#### `RF_MSG_DEVICE_CMD_CHUNK` (`0x12`)
- Hub sends one per command/button during a config push, after the `RF_MSG_DEVICE_LIST_CHUNK` frames:
  - `payload[0]`: Device index (position in the pushed device list).
  - `payload[1]`: Command/button index (position in the device's `devices.<id>.screen_buttons` array in the slot map when present, otherwise in the device's `commands` array in `devices.json`).
  - `payload[2]`: Number of entries for the device (when `screen_buttons` is `[]`, no frames are sent).
  - `payload[3..24]`: Label/command name (up to 22 bytes, NUL-padded). The remote keeps UTF-8 and blanks only control bytes (below `0x20`, and `0x7F`); the Hub matches the raw prefix (`RF_MSG_DEVICE_CMD_INDEX`).
- A remote without device browsing does not ACK this type. For a remote that does not report `RF_CAP_DEVICE_CMDS`, the Hub stops sending device commands to that slot when the first one gets no ACK; for one that reports it, a missing ACK fails the push (it is not taken for a remote without device browsing).

#### `RF_MSG_BUTTON_LIST_CHUNK` (`0x0D`)
- Hub sends one per entry during a config push (ACK'd):
  - `payload[0]`: Entry index in this push.
  - `payload[1]`: Position of the button in its activity's on-screen list (or of the key in the activity's key map).
  - `payload[2]`: `0x01` on-screen button, `0x00` hard key.
  - `payload[3..11]`: Activity ID (9 bytes): the activity the on-screen button belongs to (`"-1"` = nothing running), the activity a hard key starts (`"-1"` for a stop key), or the activity a Help key belongs to.
  - `payload[12..23]`: Label (12 bytes); for a hard key, the button name.
  - `payload[24]`: `0x01` device command, `0x02` activity start, `0x03` activity stop, `0x04` Help,
    `0x05` Sleep Timer (`RF_ATYPE_SLEEP_MENU`: opens the remote's Sleep Timer screen).
- Only these entries are sent: the hard keys that start or stop an activity (the remote plays the switch by itself) the same way in every activity, the hard keys mapped to Help (`"type": "help"`) for a remote that reports `RF_CAP_HELP_KEY`, and the on-screen buttons. Every other hard-key mapping stays on the Hub, which maps the raw key. The remote matches a start or stop key by name whatever activity runs, so such a key is sent only when the entry the Hub falls back to for a key an activity leaves unbound (`"-1"`, else `"default"`, else the map's only activity) binds it that way and no activity or layer binds the name to something else (the layers come first in the Hub's lookup and may be on); `PwrOff` and `PowerOffActivity` are pushed from any activity that binds them to a start or a stop, not only the fallback entry, and only need no activity or layer binding the name otherwise. On a touch remote this is moot for `PwrOff`, which it always plays as a stop itself (`init_act_triggers()`, `remote_key_down()`), so a layer's `PwrOff` binding is never reached from it; the layer rule is about a key an activity binds, not the `PwrOff` stop key added when no activity maps one. A key bound in some activities only stays on the Hub, which starts or stops the activity from the raw key (without the remote's Confirm question); bound in Off / Idle, it keeps that question and the start from Off. The start, stop and Help keys come first, at most 15, plus a `PwrOff` stop key when no activity maps one; then the on-screen buttons of every activity, up to 255 entries in all.
- A hard key bound to the Sleep Timer screen in the fallback layout (`"-1"`, else `"default"`) is
  sent once for each activity that does not map that key itself, with that activity as its
  context: the remote opens the screen only for a key of the running activity.
- An on-screen button or a hard key bound to `{"action": "sleep_timer"}` without `minutes` is
  sent with `0x05` to a remote that reports `RF_CAP_SLEEP_TIMER`, which opens its Sleep Timer
  screen on it (a hard key only in its own activity, as a Help key). An older remote gets such a
  button as a plain one (`0x01`): its press reaches the Hub, which does nothing for it; such a key
  stays on the Hub.
- A Help key opens the remote's Help screen while its activity runs (`RF_MSG_HELP_REQUEST`); in another activity the key goes to the Hub as a raw key. An older remote never gets Help keys: the Hub maps the raw key and calls `POST /api/activity/help`, which re-sends the running activity's commands without the power questions.

#### `RF_MSG_BUTTON_ICON` (`0x32`)
- Hub sends one right after the `RF_MSG_BUTTON_LIST_CHUNK` of an on-screen button that has an icon (`"icon"` of the button in the remote map), only to a remote that reports `RF_CAP_BUTTON_ICONS` (ACK'd):
  - `payload[0]`: The button's entry index (`payload[0]` of its `RF_MSG_BUTTON_LIST_CHUNK`).
  - `payload[1..2]`: Icon ID, little endian: a stock icon ID (`remote_stock_icons.c`, the same numbers as the activity and device icons), or a custom icon ID (`0x8000` set). A custom icon is sent after the push with `RF_MSG_ICON_START`, as the activity and device icons are. `0` for a frame that carries only layout flags.
  - `payload[3]`: Layout, only to remotes that report `RF_CAP_BUTTON_LAYOUT` (else `0`): bits 0..1 the width (`0` full, `1` half, `2` a third; favourites are always a third), `0x04` (`RF_BTN_FLAG_ICON_ONLY`) icon only (no label), `0x08` (`RF_BTN_FLAG_CONFIRM`) confirm (a second tap within 4 s), `0x10` (`RF_BTN_FLAG_HAS_LONG`) has a `longPress` binding, `0x20` (`RF_BTN_FLAG_HAS_DOUBLE`) has a `doublePress` binding. A remote with the bit then also gets a frame for a button with flags and no icon.
- A button whose icon name is neither an uploaded icon nor a stock image gets no frame. The remote draws the icon in front of the button's label in the activity's on-screen list; without one it keeps guessing an icon from the label.
- Each `RF_MSG_BUTTON_LIST_CHUNK` clears the icon of its entry, so a button that lost its icon on the Hub loses it on the remote too.

#### `RF_MSG_STEP_LIST_CHUNK` (`0x11`)
- Hub sends the steps the remote shows while an activity starts or stops, one per frame (ACK'd):
  - `payload[0]`: Chunk index in this push (at most 64 steps).
  - `payload[1]`: Step index within its sequence; bit 7 (`0x80`) marks a step of the activity's stop sequence.
  - `payload[2]`: Number of steps in the start sequence (at most 16 per activity, ending at its `Switched` step); `1` on every stop step (at most 16 per activity).
  - `payload[3..11]`: Activity ID (9 bytes), `"-1"` for power off.
  - `payload[12..13]`: Step delay in ms (16-bit little-endian; 250 when the step has none, capped at 20000; the delay of a `Delay` step that follows is added, up to 60000, and a `Delay` before the first command is a step named `Delay`).
  - `payload[14..24]`: Step name (11 bytes).
    An `If` step (`docs/API.md` 4.6c) is one entry: its name is the first device of its condition, cut to 11 bytes on a character (`If` when the Hub does not have that device, or when its name is `Switched`, which marks the end of the list), its delay 250. The steps of its branches are not in the list: which branch runs is known only when the Hub gets there, and `RF_MSG_STEP_STATE` (`0x4A`) then names its steps.
  - `payload[21]`, only in a step named `Warmup`: 1 + the device's index in the device list.
- Warmup: before the start sequence the Hub waits the longest `powerOnDelay` (1500 ms when a device has none) of the devices it powers on: devices of the new activity that the leaving activity does not use, that are not `isPowerAlwaysOn` and that the start sequence does not power on (`PowerOn`, `PowerToggle` or `Power`). Only the leaving activity is unknown at push time, so a start sequence begins with one `Warmup` step per such device (at most 4, longest first, capped at 60000 ms), and the remote keeps the longest one whose device the leaving activity does not use (`RF_MSG_ACT_DEVICES_CHUNK`). Only remotes that report `RF_CAP_SWITCH_START` get these steps; an older remote gets the list without them, its step numbers counted without them. They fill only the room the other steps leave of the remote's 64: an activity gets all its Warmup steps or none, the first activities first.

#### `RF_MSG_ACTIVITY_REQUEST` (`0x15`)
- Remote transmits to start an activity or power off (no ACK flag):
  - `payload[0..11]`: Activity ID, NUL-padded; `"-1"` = power off. A power off while the Hub is
    already off does nothing, unless it has `RF_ACT_REQ_RESEND_OFF`.
  - `payload[12]`: flags (`RF_ACT_REQ_FLAGS_OFF`), `0` from older remotes (a switch or a power
    off). `0x01` (`RF_ACT_REQ_RESTART`): restart the running activity, the ID being that activity:
    the Hub runs its start sequence again without its stop and without a switch (`docs/API.md`
    4.3b); ignored with `"-1"`. `0x02` (`RF_ACT_REQ_RESEND_OFF`), with `"-1"` only: while the Hub
    is already off, send the discrete power offs again, no switch (`docs/API.md` 4.4
    `resendOff`, #534); today's `remote_ui` sets it only after a second press of Off; ignored with
    an activity ID or while an activity runs (a plain power off). An older Hub reads only the ID
    and does nothing on either flag. No capability bit: the byte is zero in older remotes' frames.

#### `RF_MSG_DEVICE_CMD_INDEX` (`0x13`)
- Remote transmits when a command is chosen in the device browser:
  - `payload[0..3]`: Shortened Device ID (4 bytes, null-terminated).
  - `payload[4]`: Command/button index.
  - `payload[5..24]`: First 20 chars of the sanitized label/command name prefix.
- When `devices.<id>.screen_buttons` exists in the slot's key map, the Hub resolves the button at that index (if its sanitized label matches the prefix) or the first button whose sanitized label matches the prefix, and sends its `command` to its `deviceId`; if nothing matches (or `screen_buttons` is `[]`), it sends nothing (no fallback to `devices.json`). When `screen_buttons` is absent, the Hub falls back to `devices.json` commands in the same way, matching the prefix against each command's name. For a `HomeAssistant` device (5.3) it matches the prefix against the command's `label` instead (its name when it has none), which is what `RF_MSG_DEVICE_CMD_CHUNK` carried for it: a label is seldom its name (`Toggle` for `PowerToggle`).

#### `RF_MSG_DEVICE_CMD_REQUEST` (`0x16`)
- Remote transmits for a screen button (bit 0 of the flags byte set; `rf_send_screen_button_press()`):
  - `payload[0..9]`: Activity (or device) id of the screen.
  - `payload[10]`: Button index.
  - `payload[11..22]`: Button label (first 12 chars).
  - `payload[23]`: Flags: `0x02` (`RF_CMD_FLAG_FAVORITE`) the index is one of the activity's
    favourites, not its on-screen buttons; `0x04` (`RF_CMD_FLAG_PRESS`), `0x08` (`RF_CMD_FLAG_HOLD`),
    `0x10` (`RF_CMD_FLAG_RELEASE`) report sustained hold/release on screen buttons from
    `RF_CAP_LONG_PRESS` remotes. `0` from older remotes (treated as tap).
  - The Hub sends the button's command from the remote's key map; a button that is not in the map sends nothing.
- Direct device command execution (flags bit 0 clear). The Hub still accepts it; today's `remote_ui` does not send it:
  - `payload[0..3]`: Shortened Device ID (4 bytes, null-terminated).
  - `payload[4..24]`: Command name (up to 21 chars, null-terminated).

#### `RF_MSG_BATTERY_STATUS` (`0x18`)
- Remote transmits battery status:
  - `payload[0]`: Battery percentage (0–100%).
  - `payload[1]`: Charging flag (`0x01` charging, `0x00` discharging).
  - `payload[2..3]`: Voltage in millivolts (16-bit unsigned little-endian).

#### RF OTA transfer (`0x22`..`0x25` and the `0x60` data frame)
- `RF_MSG_OTA_START` (`0x22`, ACK'd): `payload[0..3]` image size, `payload[4..5]` chunk count for the stop-and-wait transfer (22-byte chunks), `payload[6..9]` CRC32 of the image (identifies a checkpoint). The remote's ACK: `payload[1]` status (`0x02` battery under 40 % and not charging, `0x03` cannot write, also when `/tmp` has no room for the image or the image size is outside 1..1,441,770 bytes, `RF_OTA_MAX_BYTES` = 65535 chunks of 22 bytes), `payload[2..3]` the 22-byte chunk to resume from (checkpoint made by a stop-and-wait transfer), `payload[4]` = `0xF1` (`RF_OTA_WINDOWED`) if the remote supports the windowed transfer, `payload[6..7]` the 26-byte chunk to resume from (checkpoint made by a windowed transfer). A remote cannot continue a checkpoint with the other kind of frames; it starts over. Before `RF_MSG_OTA_START` the Hub sets its CC2544 to power mode `0x30` (section 4.2) and sends up to 4 `RF_MSG_WAKE` frames; it then sends `RF_MSG_OTA_START` up to 10 times (1 s wait for the ACK, 0.8 s pause). The remote sets its own radio to `0x30` when it accepts the frame, and leaves OTA mode (keeping its checkpoint) after 60 s without a frame.
- Stop-and-wait transfer (`RF_MSG_OTA_CHUNK` `0x23`): `payload[0..1]` chunk index, `payload[2]` length, `payload[3..24]` up to 22 data bytes. The Hub asks for an ACK on every 4th chunk and waits for it (15 retries with backoff and CC2544 wake pulses), 15 ms between chunks. About 20 chunks/s (440 B/s) on a Harmony Ultimate. Used for remotes that do not announce `0xF1`.
- Windowed transfer (remote announced `0xF1`): the Hub streams **OTA data frames**, which have no message type: like Logitech's own HOT continuation packets they use the header byte `0x60`: `12 <slot> <0x60 | idx[3:0] | ack> <idx[11:4]> <data[26]>` (30-byte Hub frame; the remote reads it as `20 <pipe> 12 <slot> <hdr> <idx[11:4]> <data[26]>`). `ack` = `0x10` asks for an ACK; the chunk index is 12 bits and the remote completes it from the chunk it expects next; the last chunk is shorter (the remote knows the image size). Every ACK carries the remote's contiguous chunk count in `payload[2..3]`, its bits 16..23 in `payload[5]` (0 from older remotes), and `0xF1` in `payload[4]`. The Hub's CC2544 queues 8 frames and drops frames beyond that, so the Hub keeps at most 6 in its queue: it counts the radio's report for each delivered frame (`0x8F` error reports do not count). When no report comes within the first 100 ms (an older Hub driver), it sends with 3 ms between frames instead, and goes back to the reports as soon as one comes (at 2 ms a Harmony Elite still lost frames in bursts). It asks for an ACK every 16th chunk without waiting, stays at most 64 chunks ahead of the contiguous count, and resends from that count when it has not advanced for 300 ms (go-back-N). It gives up (resumable) after 20 s without progress. A remote accepts these frames only while in OTA mode. Measured on a Harmony Ultimate at 2 ms: about 250 frames/s, 6.5 KB/s, the 667 KB image in about 100 s.
- `RF_MSG_OTA_END` (`0x25`, ACK'd): `payload[0]` = `0x01`, `payload[1..20]` first 20 bytes of the image's SHA-256. The remote checks it has every chunk (`0x05` otherwise) and that the image was written to `/tmp` (`0x03` otherwise), verifies the digest (`0x06` on mismatch, and also when `payload[0]` is not `0x01`: an image is never installed without the digest; Hubs send it since v2.0.0), checks that the unpacked `remote_ui` is an ELF file (`0x05` otherwise), installs (`0x07` when the image is good but cannot be put in place, for example no space left on `/data`, or a shared-library build that does not start there: the current binary is kept, and after the shared-library image the Hub sends the static one at the next update) and then reboots when it is on external power (cradle, USB port or wall charger); on battery it starts the new `remote_ui` in place instead (a reboot on battery switches the remote off), and a changed boot script applies at the next boot. The ACK comes after the install, so the Hub sends the same frame (same sequence number) up to 3 times, waiting 6 s each; a remote that already took it ignores the others. A remote whose checkpoint holds every chunk (its OTA_END was lost) answers OTA_START with the chunk count as the resume chunk, and the Hub then sends only OTA_END.

### 5.3 Home Assistant devices (step 2 of discussion #351)

**Status: implemented** on the Hub (`hub_rf`: `rf_ha.c`, `rf_ha_page.c`, `rf_config_push.c`) and in
`remote_ui` (`remote_ha.c`), which reports `RF_CAP_HA_DEVICES`. A remote that does not report it gets
none of these devices (docs/API.md 12.3, "Remotes"); keys and screen buttons bound to them work on
every remote, because the Hub sends the command.

#### Who gets them
- Only a remote that reports `RF_CAP_HA_DEVICES` (`payload[7]` of `RF_MSG_VERSION_REPORT`, bit
  `0x04`) gets `HomeAssistant` devices in its device list and in `RF_MSG_ACT_DEVICES_CHUNK`, and
  the frames below. Any other remote gets neither, and a change that touches only
  `HomeAssistant` devices starts no push for it.
- A device that is kept but no longer exported (`exported: false`, docs/API.md 12.3) is not sent:
  its commands are refused. A command of an exported device that is kept with `exported: false`
  while a binding names it (12.3, "Leaving the export") is sent, with the kind `0xF` below, so the
  indexes still match the device's `commands`.
- Which devices: the other devices first, then the `HomeAssistant` devices in `devices.json`
  order, up to 32 in all (`RF_MAX_DEVICES`). Those past the limit are left out, with a log line,
  so a Hub with many exported entities never pushes a real device out of the remote's Devices
  view. The slot map's `deviceOrder` (docs/API.md 7.6) then arranges the devices chosen, as for
  any device (`RF_MSG_DEVICE_LIST_CHUNK`), and every index below (`RF_MSG_HA_DEVICE`,
  `RF_MSG_HA_TEXT`) follows that order. A remote that shows the `HomeAssistant` devices under one
  row (`remote_ui`, below) keeps that row after the other devices, wherever `deviceOrder` puts
  them: there it orders them inside their groups.
- The device list frame, its name tail and `RF_MSG_DEVICE_CMD_CHUNK` stay as they are: an older
  part of the remote reads a `HomeAssistant` device like any other. `RF_MSG_DEVICE_CMD_CHUNK`
  carries the command's `label` (docs/API.md 12.2), not its `name`, cut to 22 bytes.
- In `RF_MSG_DEVICE_LIST_CHUNK` a `HomeAssistant` device with no icon of its own and no keyword in
  its name gets the icon type `0`, not `1` (the TV default of the other devices), so the remote
  draws the icon of its group (below).
- A `HomeAssistant` device gets no `Warmup` step (5.2): an activity's steps are the same for
  every remote, and a remote without the bit would lose all of the activity's `Warmup` steps for
  a device it does not have.

#### `RF_MSG_HA_DEVICE` (`0x3A`)
Hub -> remote, in the config push, right after the device's last `RF_MSG_DEVICE_CMD_CHUNK`
(ACK'd). One frame per 24 commands, in order: a device of 30 commands gets two, the second with
first index 24. A device with no `RF_MSG_DEVICE_CMD_CHUNK` (`screen_buttons` is `[]`) gets one
frame with `payload[2]` `0` in the same place, so its texts (`RF_MSG_HA_TEXT`) still follow it.
- `payload[0]`: Device index, as in `RF_MSG_DEVICE_LIST_CHUNK`.
- `payload[1]`: Flags. `0x01` (`RF_HA_DEV_OWN_ORDER`): the page has `screen_buttons` in the slot's
  map, the same in every frame of the device. A remote then draws the commands in the order they
  were sent. Without it `remote_ui` draws the page's sliders first, then the other commands. The
  other bits are `0`, and no remote may read them. A remote from before the flag ignores it and
  always draws the sliders first; a Hub from before it sends `0`.
- `payload[2]`: Number of kinds in this frame `n`, 0 to 24.
- `payload[3..14]`: The kinds, 4 bits per command in the order of `RF_MSG_DEVICE_CMD_CHUNK`: the
  command `first + i` in `payload[3 + i / 2]`, the low nibble for an even `i`. `0` `button`, `1`
  `switch`, `2` `slider`, `3` `select` (docs/API.md 12.2, `kind`); `0xF` shown, not sendable (a
  command that is not exported, a `select` whose options were left out, below, or a slider with a
  range for a remote without `RF_CAP9_HA_CLIMATE`): the remote
  shows it greyed and sends nothing. A remote that gets another value does the same.
- `payload[15]`: First command index `first` of this frame (`0`, `24`, `48`, ...).
- `payload[16..24]`: The state field each command shows (docs/API.md 12.2, `stateField`), 3 bits
  per command: the command `first + i` in the bits `3 * i` to `3 * i + 2` of the 9 bytes read as
  one little-endian number. `0` none, `1` `power`, `2` `muted`, `3` `level`, `4` `volume`, `5`
  `input`, `6` `color_temp`, `7` `hue`, and for a `select` `6` `mode`, `7` `fan_mode`; a remote that does not know a value takes it as `0`. The
  values come in `RF_MSG_HA_STATE`. The Hub fills in 12.2's defaults (`power` for a `switch`,
  `level` for a `slider`) and sends only the pairs a remote can draw, `0` for every other command:
  - `1` and `2` for a `button` or a `switch`;
  - `3`, `4`, `6` and `7` for a `slider` (`6` and `7`: a light's white and colour. A remote from
    before them draws a plain slider without a state, which still sends);
  - `5` for the device's input `select` (12.2: the first exported `select` of class `input`, or,
    without a class, with `stateField` `input`), also when it has no `stateField`. Another
    `select` with `stateField` `input` gets `0`: the state's `input` is not one of its options;
  - `6` and `7` for a `select` with `stateField` `mode` or `fan_mode` (a thermostat's), to a remote
    with `RF_CAP9_HA_CLIMATE`; `0` to any other, which then shows the list without the one chosen.

When the slot's map has `devices.<id>.screen_buttons` for the device, its entries are the
commands. An entry that names a command which is not a `HomeAssistant` command of this device is
`0`, and so is an entry with a fixed `value` (docs/API.md 12.4, "Fixed values in bindings"): a
press sends that value, so the remote draws a button, whatever the command's kind. The state
field of both is `0`.

A remote draws the device's page by these kinds (roadmap 4.10): a press for `button` and
`switch` (the integration toggles a switch, docs/API.md 12.4), a slider for `slider` and a list
of the options for `select`.

#### `RF_MSG_HA_TEXT` (`0x3B`)
Hub -> remote, in the config push, after the device's `RF_MSG_HA_DEVICE` (ACK'd). One frame per
20 bytes of each text:
- `payload[0]`: What the text is: `0` the device's `group`, `1` its `area`, `2` a command's
  label, `3` a `select` option, `4` the range of a slider (only to a remote with
  `RF_CAP9_HA_CLIMATE`).
- `payload[1]`: Device index.
- `payload[2]`: Command index (texts `2`, `3` and `4`), else `0`.
- `payload[3]`: Option index, 0 to 15 (text `3`), else `0`.
- `payload[4]`: Offset of this part in the text.
- `payload[5..24]`: Text bytes, NUL-padded.

What is sent:
- The `group` (1 to 32 characters) of every device, and its `area` (1 to 63 bytes) when it has
  one. A remote groups the devices under these: `remote_ui` shows one "Home Assistant" row
  after the other devices in its device list, and in it the groups by `group` (the domain, by
  default) or by `area` (a choice kept on the remote, `ha_group_by` in its settings), as agreed
  in discussion #351. A device with no icon of its own gets the icon of its `group`: `light` a
  bulb, `switch` a plug, `input_boolean` a power symbol, `cover` blinds, `fan` a fan,
  `media_player` a speaker, `scene` the power icon, `climate` a thermostat (the theme's where it has
  one, else the stock image); another group keeps the icon guessed from the name. The groups by domain show the
  same icon; the "Home Assistant" row shows the remote's stock home control image
  (`notification/home.png`). An icon chosen on the Hub replaces the row's or a
  group's (`RF_MSG_HA_BRIDGE`). A device's icon guessed from its name (the Hub sent it none) does
  not count as its own: the icon of its group comes first.
- A command's label (1 to 63 bytes) only when `RF_MSG_DEVICE_CMD_CHUNK` could not carry it: it
  is longer than 22 bytes. The label of an entry of `screen_buttons` is that entry's `label`.
- The `options` of a `select` command (1 to 16, 1 to 31 bytes each), in their order. The
  remote's option index is the one it sends back in `RF_MSG_HA_VALUE`.
- The `range`, `step` and `unit` of a thermostat's target (docs/API.md 12.2), in one text with a
  space between them: `15 32 0.5 °C`, up to 63 bytes, the numbers with a decimal point. A slider
  without this text is a percentage.

Texts are UTF-8. A remote joins the parts before it draws them, so a part may end inside a
character. The Hub sends at most 255 of these frames in a push, a bound on the push's time: past
that, it leaves out the command labels first (the remote keeps the 22 bytes of
`RF_MSG_DEVICE_CMD_CHUNK`), then the areas. The groups always fit (32 devices, at most 2 frames
each). The ranges come next, one or two frames each: should they ever not fit beside the groups, the
Hub sends none, and those sliders with the kind `0xF`. When the options still do not fit, the Hub leaves out the options of whole `select`
commands, from the last device's last one back, and sends those commands with the kind `0xF`
(`RF_MSG_HA_DEVICE`), so the remote never shows part of a list. The count covers
the whole push, so the Hub makes it before the push's first frame, which carries the total.

#### `RF_MSG_HA_BRIDGE` (`0x3C`)
Hub -> remote, outside the config push (ACK'd):
- `payload[0]`: `0x01` the bridge is connected, `0x00` it is not (`connected` of
  `GET /api/ha-bridge`, docs/API.md 12.6).
- `payload[1..18]`: The icons chosen on the Hub for Home Assistant (a setting of the Hub's web
  app, `/api/ha-bridge/icons`, docs/API.md 12.6), 9 icon ids, 16-bit
  little-endian: the "Home Assistant" row, then the groups `light`, `switch`, `input_boolean`,
  `cover`, `fan`, `media_player`, `scene`, `climate` (`0` from an older Hub). An id is a stock icon's, or a custom icon's (`0x8000`
  set) whose image the Hub sends before, as for any custom icon; `0` keeps the remote's own icon.
  A frame of one byte (none chosen) reads the same.

The Hub sends it after every config push that carried `HomeAssistant` devices, and whenever
`connected` or the icons change. This frame and `RF_MSG_HA_STATE` go to the same remotes: those
whose last `RF_MSG_VERSION_REPORT` has `RF_CAP_HA_DEVICES` (kept over a `hub_rf` restart in
`remote_slot<N>_version.json`), and whose last push since `hub_rf` started carried
`HomeAssistant` devices, or that had no push since then. A remote that
missed it (asleep, out of range, three ACKs lost, or a `remote_ui` that restarted) gets it again
when it is next heard: in the answer to the quick `RF_MSG_SYNC_REQUEST` it sends on every wake
(as the time is), and after `RF_MSG_VERSION_REPORT`. The Hub keeps, per slot, the frame the remote
last ACKed, and sends it again only when it differs (always after a `RF_MSG_VERSION_REPORT`). After
a `RF_MSG_VERSION_REPORT` whose config version differs from the Hub's it sends neither this frame
nor the states: a push follows, and both come at its end. While the bridge is away, the remote
greys the `HomeAssistant` devices and their commands (docs/API.md 12.6). Until the first frame it
draws them as available.

`hub_rf` reads no bus events, so `hub_daemon` tells it what changed on three loopback routes
(`hub_daemon`'s `/api/rf/*` proxy answers `404` for them):
- `POST /api/rf/ha-bridge` (`{"connected": true}`): on every change of `connected`;
- `POST /api/rf/ha-state`: the devices' states (`RF_MSG_HA_STATE`);
- `POST /api/rf/ha-icons` (body `{}`): the chosen icons changed. `hub_rf` reads them from their
  file, `/data/harmony/config/ha_icons.json`, sends the custom images to the remotes above, then
  this frame. A config push that carries the devices sends the custom images too.

Either process can restart alone:
- a `hub_rf` that starts reads `GET /api/ha-bridge`, `GET /api/device-state` and the icons' file
  before it sends any of these frames, so it never sends "none chosen" for icons it has not read.
  A read that fails (`hub_daemon` is not up yet) is tried again every 5 s, and no Home Assistant
  frame goes out before all have succeeded; a missing icons' file means none chosen;
- a `hub_daemon` that starts posts `connected` and the state of every `HomeAssistant` device once,
  also when nothing changed for it: it starts with the bridge away and the states `unknown`
  (docs/API.md 13.4), and `hub_rf` may still hold older ones.

#### The page a remote holds
A command index and an option index only mean something for the page the remote was last pushed.
A catalog changes the page on the Hub at once, and the remote gets it with its next push, which
may be much later (asleep, out of range, a failed push). The config version does not tell the
two apart: the Hub raises it when a push starts (or a remote's capabilities change), not when the
configuration changes.

So the Hub keeps, per slot, a checksum of the bytes the push sends for each `HomeAssistant`
device's page: the kind and state field of each command (`RF_MSG_HA_DEVICE`), its label
(`RF_MSG_DEVICE_CMD_CHUNK`, `RF_MSG_HA_TEXT`), its range and its options, in order. It keeps them with the
config version of that push in `/data/harmony/remote_slot<N>_version.json` (`ha_pages`), written
when the push completes, so they survive a restart of `hub_rf` or of the Hub. A device's page is
out of date for a slot when the checksum of the page it would push now differs, when the slot has
none for the device, or when the remote's last `RF_MSG_VERSION_REPORT` names another config
version than the one kept. Until the next push the Hub then:
- sends `0xFF` as `input`, `mode` and `fan_mode` in the device's `RF_MSG_HA_STATE`, and `0xFFFF` as
  `level` when a slider of the page has a range: the remote may hold another one. The other fields go
  as usual: the remote draws them by the state fields it was pushed, and they carry no index;
- answers `0x01` to a `RF_MSG_HA_VALUE` for the device.

The slot's other devices are not affected.

#### `RF_MSG_HA_VALUE` (`0x3D`)
Remote -> Hub, when a `slider` or `select` command is used on a device page (ACK'd):
- `payload[0..3]`: Shortened device ID (4 bytes, NUL-terminated), as in
  `RF_MSG_DEVICE_CMD_INDEX`.
- `payload[4]`: Command index.
- `payload[5]`: Kind the remote drew: `2` slider, `3` select.
- `payload[6..7]`: Value, 16-bit little-endian: for a slider thousandths from `0` to `1000`
  (the Hub sends `value / 1000`, docs/API.md 12.4); for a select the option index.
- `payload[8..24]`: First 17 bytes of the command's label, as sent in `RF_MSG_DEVICE_CMD_CHUNK`.

The Hub first checks that the remote holds the device's current page (above). It then takes the
command at the index and compares the first 17 bytes of its label (the whole label when it is
shorter) with `payload[8..24]`. When they differ it answers `0x01`: unlike
`RF_MSG_DEVICE_CMD_INDEX` it does not look for another command with that label, since two sliders
may share these bytes and the value would change the wrong one.
It checks that the command is a `HomeAssistant` `slider` or `select` of the kind in `payload[5]`,
and sends it with the value, origin `remote` and the remote's slot (docs/API.md 12.4). `button`
and `switch` commands go on with `RF_MSG_DEVICE_CMD_INDEX` as today. ACK status
(`payload[1]` of the ACK):
- `0x00`: sent on (the Hub does not wait for Home Assistant's answer);
- `0x01`: no such command, another label at that index, not of that kind, or a page that changed
  since the push;
- `0x02`: value out of range (above `1000`, or no such option);
- `0x03`: the bridge is not connected (or `hub_rf` does not know its state yet: it reads it for
  the next frame).

The remote sends a slider's value once, when the finger lifts, in thousandths; while the finger
moves nothing is sent (a slider with a range has buttons instead, below). A sideways drag may start anywhere on the slider but in the 40 pixels at the
left edge of the screen, which stay the page's (the swipe that goes Back); the track starts after
them, so the knob can be taken at 0 % too (a closed cover, a light that is off). It moves the value
by the distance dragged, from the value shown; with no value known it takes the point under the
finger. On a slider whose state field is `volume` one drag adds at most `300`, and sends nothing
while the volume is not known. A tap sends nothing. From a key:
- a slider sends the value shown `+ 250`, at most `1000`, and `0` after `1000`, or the same from the
  last value it sent when none is shown, and nothing when it sent none either: `0` could switch off
  a light that is on and reports no level;
- a slider whose state field is `volume` sends the value shown `+ 50`, at most `1000`, and nothing
  at `1000` or while the volume is not known, so a key never jumps to full volume or to silence;
- a slider whose state field is `hue` sends the next of twelve steps round the circle, `0` after the
  last one. A light that cannot show every colour may answer with another one: while it shows that
  answer the next step counts from the value sent, else the key would send the same step again;
- a slider whose state field is `color_temp` sends `0` already from `980` on, since the coldest
  comes back a little off. It and one whose state field is `hue` send `0`, the light's warmest
  white or red, when no value is shown and none was sent;
- a `select` sends the option after the one shown (`input`, `mode` or `fan_mode` of
  `RF_MSG_HA_STATE`), or after the last one it sent when none is known;
- a slider with a range goes one step up, as its "+".

A slider with a range (`RF_MSG_HA_TEXT` `4`), a thermostat's target, has a "-" and a "+" with the
target between them, in its unit, and under it the temperature of the room. A press goes to the next
step from the value shown, counted from the start of the range, at most the last one within it. The
remote shows the new target at once and sends it once, as thousandths of the range, 1 s after the
last press, or right away before anything else the user sends (another value, a command, a key, an
activity or one of its buttons). While the target is not known,
nothing is sent. The remote rounds a value to the step it stands for.

For up to 6 s after it sends a value the remote keeps showing it, also when a `RF_MSG_HA_STATE`
with another value comes: that frame may have left before Home Assistant applied the value. It then
shows the last value it got. A frame with the value sent ends the wait; for a slider a value at most
`10` away counts as the one sent, since it comes back rounded (a light keeps its brightness in steps
of 1/255, a cover or a fan in whole percents), and for `color_temp` and `hue` one at most `20` away (a
light keeps its white in whole mireds; `hue` round the circle, so `990` is `10` away from `0`); for a
slider with a range less than half a step. A
light shows either its white or its colour: a value sent for one ends a resend of the other, also
when only the ACK of that one is missing, and the other's slider shows no value while the one sent
is held. The new state usually takes 2 to 4 s: Home Assistant gathers changes for 2 s (docs/API.md
13.4), and the Hub sends at most one event a second for a device.

The icons and flags of `RF_MSG_DEVICE_CMD_ICONS` hold on these pages too. With **Confirm** the first
press only asks on the row and the second one, within 4 s, sends: a slider or a `select` stepped
with a key keeps the value asked for, which a tap on the slider or `OK` then sends (another drag
sends the value it ends at); a thermostat's "-" and "+" change the value asked for, and a tap between
them or `OK` sends it; in the list of a `select`'s options each option asks for itself. A
button or a switch shows its icon, alone with **Icon only**; a slider and a `select` show their name
and value, without an icon. `remote_ui` draws the slider of a light's white or colour as a band of
the colours it can take, with the one chosen in the knob. Left of the band stand the white's kelvin
(from the range in `RF_MSG_HA_STATE`, to the next 10 within it), or the command's name when it is not known,
and `RGB` for the colour.

The remote has at most one `RF_MSG_HA_VALUE` in flight per command. A newer value replaces one
still waiting for its ACK: the remote never sends again a value older than the last one it sent,
so a late resend cannot undo the newer value. Nor does it send a device's value again once a command
of that device or its `mode` went out, or a thermostat's target, `mode` or `fan_mode` once a key, an
activity or one of its buttons did: one that came after the command that switches the heating off
could switch it on again. After the last try with no ACK (the remote out of range, or a Hub before
5.3, which drops the type unread), the remote shows that the value was not sent and goes back to the
last value it knows (`RF_MSG_HA_STATE`).

#### `RF_MSG_HA_STATE` (`0x3E`)
Hub -> remote, outside the config push (ACK'd): the state of one `HomeAssistant` device as
Home Assistant reports it (docs/API.md 13.4; read with `GET /api/device-state`, 13.5):
- `payload[0..3]`: Shortened device ID (4 bytes, NUL-padded), as in `RF_MSG_HA_VALUE`.
- `payload[4]`: `0x01` the device is available (`available`), `0x00` not.
- `payload[5]`: `power`: `0x00` off, `0x01` on, `0x02` not known.
- `payload[6..7]`: `level` in thousandths, 16-bit little-endian, `0` to `1000`; `0xFFFF` none.
- `payload[8..9]`: `volume` in thousandths, as `level`; `0xFFFF` none.
- `payload[10]`: `muted`: `0x00` no, `0x01` yes, `0x02` not known.
- `payload[11]`: `input`: the index of its name in the `options` of the device's input `select`
  (docs/API.md 13.4, `input`), as `RF_MSG_HA_VALUE` sends it. `0xFF` none: no input reported, a
  device with no input `select`, one whose options were left out (`RF_MSG_HA_TEXT`), or a page
  that changed since the push (above).
- `payload[12..13]`: `color_temp`, a light's white in thousandths, as `level`: `0` its warmest,
  `1000` its coldest; `0xFFFF` none.
- `payload[14..15]`: `hue`, a light's colour in thousandths of the circle, as `level`; `0xFFFF`
  none.
- `payload[16..19]`: The range of its white in kelvin (docs/API.md 12.2, `range`), two 16-bit
  little-endian numbers, the warmest first; `0` and `0` none. Also sent while the light shows a
  colour or is off. At most one of `color_temp` and `hue` has a value: a remote takes a frame with
  both (zeros from a Hub that does not know them) as neither.
- `payload[20]`: `mode`: the index of a thermostat's mode in the `options` of its `select` with that
  state field, as `input`; `0xFF` none.
- `payload[21]`: `fan_mode`, as `mode`.
- `payload[22..23]`: `temperature`, what a thermostat measures, in tenths of a degree, 16-bit
  little-endian, signed; `0x7FFF` none.
- `payload[24]`: `0` for now (no remote may read it).

An older Hub sends `0` in the fields it does not know: `payload[12..19]` without a light's white and
colour, `payload[20..23]` without thermostats. A remote takes `payload[20..23]` all `0` as none.

On each command the remote shows the field its `stateField` names (`RF_MSG_HA_DEVICE`,
`payload[16..24]`): `level`, `volume`, `color_temp` or `hue` on a slider, `power` or `muted` on a
button or a switch, `input`, `mode` or `fan_mode` on a `select`. A command with field `0` shows no state. A field shows whenever the device
is available and the field is known, whatever `power` is: a cover reports `power` `unknown` and its position in
`level`. `power` `off` makes a `level` slider show `0`, but one with a range keeps showing its target. A device that is not available shows no
value. The remote keeps a value until the next frame or the value it sends itself. `remote_ui`
draws the icon of a device whose power is off greyed and faded in its device lists: the same icon,
the one set on the device or else the one of its group (above), with no separate image for off. A
frame for a device the remote does not have is ACK'd and dropped.

The Hub keeps no queue of these frames. Per slot it has one pending flag for each device and one
for `RF_MSG_HA_BRIDGE`, and it builds a frame from the latest state when it sends it, also for
each resend (with a new sequence number when the content changed, so a late ACK of the older
content does not count for it). So a newer state replaces one still waiting, and at most one frame per device is
pending. At most one `RF_MSG_HA_BRIDGE` or `RF_MSG_HA_STATE` is in flight per slot, the bridge's
first. A slot gets neither while a push, an RF OTA or a blob transfer (below: the IR tables, a remote
plugin) runs: they stay pending and go after it.

The Hub sends a device's frame when any of these fields changes (also the indexes to `0xFF` when the
page changes, or another `range`), to the remotes named at `RF_MSG_HA_BRIDGE`; after `RF_MSG_HA_BRIDGE` at the end of a push (all devices); and all of them
again after a `RF_MSG_VERSION_REPORT` with the Hub's config version (`remote_ui` started and has
none). Only the devices the remote's last push carried get one: a device exported since waits for
the next push. Before its first push since `hub_rf` started a remote gets every device's. A remote
that does not ACK one (asleep) gets the rest the next time it is heard. `hub_daemon` gives
`hub_rf` the changes of its `device_state` event on `POST /api/rf/ha-state` (`{"devices":
[{"device": "11", "available": true, "power": "on", "level": 0.07, "volume": null, "muted": null,
"input": null, "color_temp": null, "hue": null, "mode": null, "fan_mode": null, "temperature":
null}]}`, at most once a second per device, docs/API.md 13). When it gives every device's state
(after its start, or some seconds after a post that failed) the first post also has `"all"`, the
ids of all of them (`{"all": ["11", "13"], "devices": [...]}`): `hub_rf` drops the devices it does
not name.

#### Cost
Per `HomeAssistant` device the push grows by one `RF_MSG_HA_DEVICE`, one or two frames for the
group, up to four for the area, and the frames of the long labels and options. Ten devices of
six commands with short labels add about 30 frames, under half a second of a streamed push. A
change of a device's state is one `RF_MSG_HA_STATE` per remote.
#### Blob transfer and infrared from the remote (`0x40`..`0x43`)
A Harmony Elite or Ultimate has its own IR emitter. A device or command whose IR port mask has
bit `0x80` ("RF remote", `IR_PORT_REMOTE`) is sent from the remote, not from the Hub.

- **Capabilities.** `payload[7]` of `RF_MSG_VERSION_REPORT` (the third capability byte, 4.x):
  `0x01` (`RF_CAP_IR_TX`) the remote sends IR, `0x40` (`RF_CAP_IR_RX`) it learns IR. The remote now
  sends 12 bytes (5.1). Both bits only on Linux 6.18 with the device open.
- **Blobs.** One transfer for every large piece of data, shared with the remote plugin packages
  (docs/REMOTE_PLUGINS.md): the same frames and statuses for every kind. The plugin packages have
  their own receiver and sender for now (`remote_plugin.c`, `rf_plugin.c`), the IR kinds theirs
  (`remote_blob.c`, `rf_blob.c`): the remote sends a START to the one of its kind, and refuses a
  START with `0x01` (busy) while the other has a blob open; the Hub starts no transfer of one
  while the other runs. Kinds (`RF_BLOB_KIND_*`): `0x01` a remote plugin package (`tar.gz`),
  `0x02` the IR protocol table (`ir_tables.h`, `HIRT` 1), `0x03` the remote's IR config
  (`ir_remote_config.h`, format 1, its own config version in byte 1), `0x04` a learned code (raw
  timings as text, remote to Hub), `0x05` a system update of the remote. Formats: `0x01` `tar.gz`, `0x02` raw (the IR kinds: the data
  names its format; a wrong one fails at the install).
  - `RF_MSG_BLOB_START` (ACK'd): `[0]` kind, `[1]` format, `[2..5]` size (LE, at most 16 MB; a plugin package at most 4 MB),
    `[6..9]` CRC-32 of the blob (LE); size and CRC name the transfer for a resume. ACK
    `payload[1]` status (`RF_BLOB_*`): `0x00` send it, `0x01` busy (an update, another blob),
    `0x03` no room, `0x04` too large, `0x05` kind or format not taken here (a stock kernel, no IR
    emitter), `0x08` the receiver holds this blob already (same size and CRC: nothing follows; the
    protocol table is sent once this way), `0x09` no external power (kind `0x05`; also for a START
    that resumes). With `0x00` a remote puts `0xF1` (`RF_OTA_WINDOWED`) in `payload[4]` and the
    windowed chunk to resume from in `payload[6..8]` (24 bits; older remotes send 0 in `[8]`), the
    22-byte chunk to resume from in `payload[2..3]`.
  - The data: the windowed OTA data frames (5.2: 26 bytes each, paced by the radio's reports, an ACK asked every 16th
    chunk, go-back-N; the remote takes them while a blob is open), or `RF_MSG_BLOB_CHUNK` frames,
    stop-and-wait: `[0..1]` chunk index (LE), `[2]` length 1..22, `[3..24]` the bytes; each ACKed
    with the contiguous chunk count in `payload[2..3]` and `0xF1` in `payload[4]`.
  - `RF_MSG_BLOB_END` (ACK'd): `[0]` `0x01` (SHA-256), `[1..20]` the first 20 bytes of the blob's
    SHA-256. The receiver checks it has every chunk, the size, the CRC-32 and the digest (`0x06`
    otherwise, a partial blob is kept for the resume), installs it, then ACKs: `0x00`, or `0x07`
    with the reason in `payload[2]`. The Hub sends END up to 3 times, 8 s each; a repeat after the
    install gets the same answer.
  - Remote to Hub (kind `0x04` only, at most 16 KB): the same frames, stop-and-wait chunks only.
  - The Hub pushes the protocol table (only when the IR config has codes; about 65 KB once, then
    `0x08`) and the IR config after every config push to a remote with `RF_CAP_IR_TX`, in power
    mode `0x30`. The remote keeps both in `/data/ir` outside the update.
- **IR config.** Every IR command bound to the remote, as the code the Hub would send (a Harmony
  keycode, Pronto or a learned raw code) with the device's `pressMinRepeats`, the header's
  repeat count and whether a hold repeats. Bindings say which code a key sends by itself: hard keys
  per activity (as the Hub resolves them with no layer on; a key that any layer binds is left to
  the Hub), on-screen buttons and favourites per activity, device pages per device. Bindings with a
  long or double press, a value, a plugin or another transport are left out.
- **Key frames.** A remote that sent the code itself sets `0x40` (`RF_FLAG_IR_SENT`) in the frame
  flags of `RF_MSG_BUTTON_PRESS`, `RF_MSG_DEVICE_CMD_REQUEST` and `RF_MSG_DEVICE_CMD_INDEX`, and
  `0x80` (`RF_FLAG_IR_TOGGLE`) for the toggle bit it used. The Hub then does not ask a remote for
  that command; its own outputs (when the command has them too) send the same toggle bit.
- **`RF_MSG_IR_PLAY` (`0x43`, ACK'd).** For a command the Hub starts (an activity step, the app,
  a key of a remote without the IR config): `[0]` IR config version, `[1..2]` code index (LE),
  `[3]` action (`0` tap, `1` press, `2` release), `[4]` toggle bit `0`/`1`, `0xFF` the remote's
  own. ACK status: `0x00` sending, `0x01` another IR config version or no such code (the Hub pushes
  the config again), `0x02` failed, `0x03` busy. A remote that does not answer is woken once with
  `RF_MSG_WAKE`. The Hub asks the remote that started the running activity, else the remote heard
  last; only one whose IR config has the Hub's present list of commands, as the index counts in
  that list. A press repeats on the remote until its release, 60 s at most: the release goes to the
  same remote with the index of the press.

#### Remote plugins: blob transfer (`0x40`..`0x42`), `RF_MSG_PLUGIN_CTRL` (`0x44`), `RF_MSG_PLUGIN_DATA` (`0x45`)
docs/REMOTE_PLUGINS.md describes the packages; these frames carry them. Only a remote that reports
a theme or plugin API (`payload[10..11]` of `RF_MSG_VERSION_REPORT`) gets them; `0x43` is not used.
- `RF_MSG_BLOB_START` (`0x40`, ACK'd): `payload[0]` kind (`0x01` plugin package, `0x05` the remote's
  Linux 6.18 system, see below; a kind the remote does not know is refused with `0x05`), `payload[1]`
  format (`0x01` tar.gz, `0x03` tar), `payload[2..5]` size (1 to 16,777,216 bytes, `RF_BLOB_MAX_BYTES`;
  a plugin package at most 4,194,304, and 1,048,576 for both on remotes up to 4.1.0, which answer
  `0x04`), `payload[6..9]` CRC32 (with the size it names the blob for a resume). The
  ACK's `payload[1]`: `0x00` ready, `0x01` busy (an update runs), `0x03` no room in `/tmp`, `0x04`
  too large, `0x05` kind or format not known, or a stock-kernel remote. Ready: `payload[4]` =
  `0xF1` (`RF_OTA_WINDOWED`), `payload[6..8]` the 26-byte chunk to resume from (24 bits; `[8]` is 0 from
  older remotes), `payload[2..3]` the
  22-byte chunk to resume from. The Hub sends up to 4 `RF_MSG_WAKE` first and both sides use power
  mode `0x30` for the transfer, as for an OTA.
- Data: the OTA data frames (header `0x60`, 26 bytes, windowed, see the RF OTA transfer above),
  which a remote takes while a blob is open and no OTA runs; or `RF_MSG_BLOB_CHUNK` (`0x41`, ACK'd,
  `payload[0..1]` chunk index, `payload[2]` length, `payload[3..24]` up to 22 bytes; the ACK carries
  the contiguous count in `payload[2..3]`, and its bits 16 to 23 in `payload[5]`). The Hub's sender
  keeps at most 6 frames in its radio's queue of 8, counted from the radio's own reports (`0x42`
  delivered, `0x8F` refused), and at most 64 chunks ahead of the remote's count. A blob without data for 60 s is closed; the received
  chunks stay in RAM for a resume of the same blob.
- `RF_MSG_BLOB_END` (`0x42`, ACK'd): `payload[0]` = `0x01`, `payload[1..20]` the first 20 bytes of
  the blob's SHA-256. The remote checks it has every chunk and the digest (`0x06` otherwise), then
  unpacks and installs the package before it answers: `0x00` installed, `0x07` refused with
  `payload[2]` an `RF_PLUGIN_ERR_*` (`rf_proto.h`: archive, manifest, id, reserved name, missing
  feature, file check, space, type, API, platform). The Hub sends the same frame up to 3 times,
  waiting 8 s each; a remote answers a repeated END with the result of the first.
- Kind `0x05`, a system update: the tar of `build/build_remote_system.sh` (kernel, root file system,
  `init` and the `install.sh` that installs them). START is refused with `0x09` when the remote is not on
  external power, `0x01` while its last system update is not confirmed, `0x03` without room on the data
  volume. A START that resumes is checked the same way, except the room. END on battery gives `0x09`
  and keeps the received file, so the next START resumes at its end. END: the remote unpacks the bundle and runs `install.sh check`; `0x07` has its exit status in
  `payload[2]` (`RF_SYS_ERR_*`). After `0x00` it installs, restarts, and removes the "unconfirmed" mark on
  the first Hub frame; without one for 10 minutes it restarts into the previous system.
- `RF_MSG_PLUGIN_CTRL` (`0x44`, ACK'd), Hub -> Remote: `payload[0]` operation (`0x01` list, `0x02`
  remove, `0x03` set theme, `0x04` launch an app, `0x05` stop the app, `0x06` ask the user to open
  an app), `payload[1]` its argument (set theme: `0x00` now, `0x01` day, `0x02` night; launch: the
  entry), `payload[2..18]` the plugin id (1 to 16 of `a-z 0-9 -`, NUL padded). The ACK's
  `payload[1]` is `0` or an `RF_PLUGIN_ERR_*`. The list comes after the ACK as frames from the
  remote: `payload[0]` = `0x81`, `payload[1]` index, `payload[2]` count, `payload[3]` type (`0x01`
  theme, `0x02` app) with flags (`0x10` in use, `0x20` day theme, `0x40` night theme),
  `payload[4..6]` version, `payload[7..23]` id; then `0x82` with the count in `payload[2]`. A remote
  also sends `0x84` (`payload[1]` app state: stopped, running, paused, crashed; `payload[2..]` id)
  when its app starts or stops.
- `RF_MSG_PLUGIN_DATA` (`0x45`, ACK'd, both ways): `payload[0]` message id, `payload[1]` fragment
  index, `payload[2]` fragment count, `payload[3]` length (1 to 21), `payload[4..24]` data. The
  message is the app's id, a NUL and the JSON text of one gateway request, answer or event (at most
  4 KB).

## 6. Reverse Engineering Reference Mapping

Source traces from disassembly of stock binaries (`hal_hub` and `hal_remote`):

| Stock Function (`libhal`) | Binary / Address | Protocol Role |
| :--- | :--- | :--- |
| `libhal_rf_init` | `hal_remote: 0x00019a70` / `hal_hub: main` | Initializes RF subsystem; sets role `is_device = 1` on Remote, `0` on Hub |
| `hot_init` | `hal_remote: 0x0001f5e8` | Sets role global `DAT_0003b530`, allocates buffers, spawns `hot_thread` |
| `hot_set_powermode` | `hal_remote: 0x0001ef60` | Sends `20 <mode> 00 00 00 00 00`; configures receiver power mode |
| `hot_send_message_and_data` | `hal_remote: 0x0001d840` / `hal_hub: 0x0042c3c8` | Formats Report `0x12` (Hub) vs Report `0x20` (Remote) |
| `hot_thread` | `hal_remote: 0x0001e28c` | Registers receive filters: `0x20` on Remote, `0x12` on Hub |
| `hot_recv_parse_packet` | `hal_remote: 0x0001df14` | Parses received 32-byte (Remote) or 30-byte (Hub) data packets |
| `libhal_getactivedongle` | `hal_remote: 0x00018eb0` | Sends 10-byte pulse `12 01 00 ...` to synchronize hopping channel |
| `libhal_rf_device_pair_write` | `hal_remote: 0x00019e50` | Sends pairing start command `10 FF 80 B2 01 01 00` |
| `libhal_get_paired_device_info`| `hal_remote: 0x000193d4` | Queries pipes `0x03`, `0x20..0x40` via `10 FF 83 B5` |

---

## 7. 2.4 GHz Air Interface (nRF52840 Host Replacement)

This section documents the over-the-air PHY and framing recovered from static analysis of CC2544 host firmware (`v39.01`) and verified live over-the-air on an nRF52840 USB dongle acting as a clean-room CC2544 host replacement against Harmony Elite (Juniper, `0x4021`) and Harmony Companion / Smart Control (`0x401E`) remotes. No private device addresses or Logitech binaries are included.

### 7.1 Physical Layer Parameters (Hardware Verified)

| Parameter | Value | Notes |
| :--- | :--- | :--- |
| Modulation / Rate | **2 Mbps GFSK** | Nordic `Nrf_2Mbit` compatible |
| Whitening | **Disabled** | CC2544 `PRF_PKT_CONF` whitening off |
| Preamble | **1 byte (`0xAA`/`0x55`)** | nRF52840 `PLEN_8bit` |
| Framing | **Enhanced ShockBurst (ESB) DPL** | 9-bit PCF: 6-bit `LEN` + 2-bit `PID` + 1-bit `NO_ACK` |
| CRC | **CRC-16/CCITT** | Polynomial `0x1021`, init `0xFFFF`, address included (`SKIPADDR = Include`) |
| Bit / Byte Order | **Big-Endian payload/PCF/CRC** | On nRF52840, `BASE0`/`PREFIX0` are still shifted LSBit-first per byte with `BASE0[7:0]` sent first; apply per-byte `bitrev8` to address registers |
| Hardware Verdict | **nRF52840 GO (no PHY gap)** | Live captures achieved >99% hardware CRC-16 OK with zero software dewhitening or CRC workarounds |

### 7.2 Channel Table
CC2544 uses a 24-channel table spanning **2405–2474 MHz** in 3 MHz steps (`RF_FREQ_MHZ = 2400 + ch`):

```
5, 8, 11, 14, 17, 20, 23, 26,
29, 32, 35, 38, 41, 44, 47, 50,
53, 56, 59, 62, 65, 68, 71, 74
```

- In host mode, the Hub parks on one active channel while remotes transmit to it and re-scan if ACKs are lost.
- Live tests observed operational traffic on channels `5` (2405 MHz), `65` (2465 MHz), and `68` (2468 MHz).

### 7.3 Addressing Model
- **Operational 5-byte ESB address:**
  - Bytes `0..3`: 4-byte Hub base address (`83 B5 03` register bytes `5..8`).
  - Byte `4`: 1-byte per-remote pipe prefix from `83 B5 2n` (`EQUAD_2n`) byte `5` (not `83 B5 3n`).
- **Public pairing address (eQuad/Unifying):** `0xBB0ADCA575` (5 bytes, MSB-first on air: base `BB 0A DC A5`, prefix `75`).
- **Pairing exchange (22-byte ESB payloads, device to host; the host's reply rides in the ACK payload of a later device frame):**
  - The device sends type `0x5F` (`0x1F` plus the `0x40` keep-alive flag); the host accepts type `0x1F` only while pairing is open (host `80 B2 01`): step 1 on the pairing pipe, steps 2 and 3 on the device's new pipe.
  - Step 1 request: `[r] 5F 01 00 00 00 00 00 [b7] [b8] [equad_hi] [equad_lo] [b11=04] [b12] [b13] [b14] 00.. [csum]`. The host checks `b14` bit 2, `b11 == 04` and `b8 >= 08`.
  - Step 1 reply: `[r] 1F 01 [hub_addr:4] [prefix] [b8] 88 0B 04 01 [b13] [b14 & 0x2F] 00 00 00 00 [flag] 00 [csum]`. The prefix comes from a counter that skips `01..06`, `0x75` and prefixes in use. Confirmed independently: the remote stores this reply as its pipe record (`83 B5 20` returns `[prefix] [b8] 88 0B 04 01 [b13] [hub_addr:4]`).
  - After each request the device sends 5-byte keep-alive polls `[r] 40 00 08 [csum]` (about 9 ms, then 1.2 ms later) and takes the host's reply from the ACK payload of a poll.
  - Step 2 and step 3 do not use the pairing address: once the device has the step 1 reply it sends them on its new address (Hub base address + the prefix from step 1). The host must already listen there.
  - Step 2: the device sends `[r] 5F 02 [nonce:4] [serial:4] ..`; the host answers `[r] 1F 02 [host nonce:4] [serial:4] [b11..b14] [b15] .. [csum]`.
  - Step 3: the device sends `[r] 5F 03 01 [len] [name..]` (e.g. `07 "Juniper"`); the host answers `[r] 0F 06 02 03 ..` (9 bytes plus checksum) and reports `10 <pipe> 4A ..` to its host processor. The device confirms with `[r] 4F 06 01 00..` and then starts normal traffic on the new address.
  - Checksum: two's complement, `csum = (-sum(bytes[0..n-1])) & 0xFF`.
  - Status: verified on air. A clean-room nRF52840 host completed all three steps with an Elite (radio v72.00); the Elite stored the host's address and the link came up.
  - ACK turnaround: the host's ACK must start about 130 us after the device's frame ends (a real Hub: ~133 us). An nRF52840 meets this only with the DISABLED->TXEN short; an ACK started by the CPU in the interrupt never reached the device. The ACK PID is the host's own counter; the device does not check it.
  - The remote's radio (v72.00) has no unpair command (`80 B2` takes only `01`). Unpair zeroes its pipe records in test mode: `80 D0 01`, `82 B5 20` and `82 B5 30` with zeros, `80 D0 00`; each write is answered, and `83 B5 20` reads the result back. While the old record is still stored, `80 B2 01` keeps failing with `10 FF 8F 80 B2 04` (connect fail).

### 7.4 On-Air Payload & Turnaround Timing
- **Application frames (32-byte ESB payload, plaintext, last byte a checksum: all bytes sum to 0):**
  - Uplink (remote -> Hub): `00 D2 [slot] [hdr/seq] [msg_type] [flags] [payload...]`.
  - Downlink (Hub -> remote, in the ACK payload): `01 [type] 48 [hdr/seq] [msg_type] [flags] [payload...] [csum]`. The remote's CC2544 drops byte 0 and hands remote_ui `20 [slot] [type] 48 [hdr/seq] [msg_type] ...` (section 3.2). A stock Hub's CC2544 sends type `0x12`.
  - **Type `0x10`..`0x12` from a non-stock host never reaches remote_ui** (verified 2026-12-21 against the Elite, CC2544 v72, sweeping byte 1 over 32-byte frames): every other type passes byte for byte; these three the remote's CC2544 keeps to itself, as HID++ reports addressed to it. What lets a stock Hub's `0x12` frames through is not known (not the bond record, not byte 2, not the ACK PID). An nRF52840 host therefore sends type **`0x13`**, and remote_ui takes `0x12` and `0x13` alike (`RF_IS_HUB_SUBID`, `rf_proto.h`). HID++ `0x10`/`0x11` reports never go on air: `hub_rf`'s are addressed to the Hub radio itself (device index `0xFF`) and answered locally.
- **ESB ACK & turnaround (`TIFS`):**
  - Downlink frames ride inside standard **ESB ACK payloads** returned immediately after a CRC-OK uplink frame.
  - Because `nRF52840` `RU_Fast` (`40 µs` ramp-up) can transmit an empty 2 Mbps ACK (`40 µs` air time) *before* the remote's ~`130–144 µs` RX window opens (Ghidra `radio_init` `CODE:3992`: `PRF_TIFS` reg `0x607E = 0x90` / `144 µs`, retransmit delay `0x6014..6015 = 0x04BC` / `1212 µs`), an nRF52840 host must start the ACK in hardware: the DISABLED->TXEN short with `TIFS` set to about 130 µs (section 7.3). An ACK the CPU starts from the radio interrupt never reached the device.
  - **Deduplication & retry caching:** Track `(PID, RXCRC)` per pipe. Re-send the cached ACK payload on exact duplicates without forwarding duplicate frames to the host (`/dev/rfspi`).

### 7.4.1 `hub_rf` with a USB radio (Linux hosts)
`hub_rf` speaks to the radio with plain `read()`/`write()` of these frames, so a USB HID radio whose
reports have the CC2544's IDs and lengths (`0x10` 7 bytes, `0x11` 20, `0x12` 30, `0x20` 32) works
through its `/dev/hidrawN` node unchanged. The `host` build target (`build/compile_all.sh host`)
builds `hub_rf` with the other host daemons. Two environment variables adapt it:
- **`RF_SPI_DEV`**: the radio's device (default `/dev/rfspi`), e.g. a udev symlink to the hidraw node.
- **`RF_PAIR_BUTTON_DEV`**: the input device of the Pair button (default `/dev/input/event0`, the
  Hub's button); `none` for no button. On a PC `event0` is often a keyboard, whose every key would
  start pairing.

The reference USB radio is the nRF52840 dongle firmware in
[Harmony-NG/harmony-ng-rf-dongle](https://github.com/Harmony-NG/harmony-ng-rf-dongle); harmony-ng-linux
installs the udev rule and the `hub_rf` service for it.

A remote needs a remote_ui that takes sub-ID `0x13` before a dongle Hub can send it anything,
remote OTA included: an older remote_ui drops the OTA data frames too. Update such a remote from a
stock Hub or over USB first.

### 7.5 Crypto & Bond Table Notes
- **Touchscreen application frames (`0x12`/`0x20`):** transmitted in plaintext on air (confirmed by live ASCII capture).
- **CC2544 `v39.01` AES:** contains an AES-128 CTR-style helper invoked on a single RX path with per-slot 16-byte keys (used for encrypted/pairing payloads); `v72.00` has no direct `ENCCS` hits.
- **CC2544 NV bond layout:** ping-pong 1 KB flash pages at `0x7400` and `0x7800` (XDATA `0xF400`/`0xF800`).

### 7.6 Verified vs. Pending Validation
- **Verified on hardware:** 2 Mbps GFSK, whitening off, CRC-16/CCITT hardware OK, `bitrev8` + `BASE0[7:0]`-first addressing, simultaneous Hub-mode RX for Elite (`0x4021`) and Companion (`0x401E`), live unmodified `hub_rf` startup/operation over USB HID `/dev/hidrawN` -> `/dev/rfspi`, and bidirectional `TIME_SYNC` ACK payloads.
- **Verified on air (nRF52840 dongle, Elite v72.00):** the `0xBB0ADCA575` pairing handshake (all three steps, section 7.3), with the ACK started by the DISABLED->TXEN short; the Elite stored the host's address and the link came up.
- **Pending:**
  - Soak test of the ACK timing (no "No Hub" drops on Elites over a long run).
  - Bond persistence in flash across a power cycle of the remote.
  - `0x30` transfer mode.
- **Verified 2026-12-21 (nRF52840 dongle, Elite, `hub_rf` on Linux):** config push (`CONFIG_END` complete, 24 frames in order), `TIME_SYNC`, remote config backup, button press/hold/release, and a full remote OTA over RF (331 KB image, 12,754 windowed chunks in ~55 s, installed and restarted).
