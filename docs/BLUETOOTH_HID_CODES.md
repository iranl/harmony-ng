# Bluetooth HID Button & KeyCode Reference

Harmony Hub supports emulating a Bluetooth HID Keyboard & Consumer device. Custom Bluetooth commands can be assigned using the format:

```text
HID:<Page>:<Usage>
```

- `<Page>` is a 2-digit hexadecimal HID Usage Page (`07` for Keyboard / Keypad, `0C` for Consumer / Media).
- `<Usage>` is a 4-digit hexadecimal HID Usage ID.

The Hub sends two ranges as codes: page `07` with usage `0001` to `00FF`, and page `0C` with usage `0001` to `03FF`. A code with another page or usage is not sent as a code: the Hub then sends the command by its name. A command can also have one of the [Built-in Key Names](#built-in-key-names) as its code, or a [script](#scripts). The stock Logitech keycode form `G:HID 16 Bit:()(PP00UUUU)():1` (page `PP`, usage `UUUU`) is accepted as well. Such a code is sent without modifiers. Stock Logitech writes a shortcut's modifier byte in the middle (`PPMMUUUU`: Win+1 is `0708001E`, Ctrl+Alt+9 `07550026`), so the stock config migration (`tools/migrate_hub_configs.py`) stores a stock key with Ctrl, Shift, Alt or Win as its key name with them in front (Win+1 becomes `win+1`, see [Built-in Key Names](#built-in-key-names)) and a modifier alone as its own usage (Win, `07080000`, becomes `HID:07:00E3`), and lists in its warnings each command whose modifier it could not keep (a key without a name, such as a Consumer key) or read from a modifier byte in a short bracket, a stock form not confirmed yet: check those commands.

A tap sends the key down and up. A key held on a remote goes down at the press and stays down until the release (the Hub releases it by itself after 10 seconds when no release arrives); the hold events in between send nothing, the host repeats a held key itself.

---

## 1. Consumer & Media Controls (Usage Page `0x0C`)
Used for standard streaming box navigation, Android TV / NVIDIA Shield / Apple TV / Fire TV media controls, and audio volume.

Buttons of a BLE remote or keyboard paired in the Bluetooth remote slot: a Consumer usage the Hub has no name for is forwarded as `consumer_0x00ab` (usage `0x00AB`, four lower-case hex digits). It can be mapped under **Key mapping** like any other button, and Home Assistant or a plugin receives that name. The usages below, and those named by `parse_button()` in `bt_remote.c`, keep their names.

| Button / Function | HID Code | Description |
|:---|:---|:---|
| **Home** | `HID:0C:0223` | AC Home (Android TV / Shield / Fire TV / Apple TV Home) |
| **Back** | `HID:0C:0224` | AC Back (Return to previous screen) |
| **Menu** | `HID:0C:0040` | Menu / Context Options (the key name `Menu` is `HID:0C:008D` instead, see [Built-in Key Names](#built-in-key-names)) |
| **Play / Pause (Toggle)** | `HID:0C:00CD` | Play / Pause toggle |
| **Play** | `HID:0C:00B0` | Dedicated Play |
| **Pause** | `HID:0C:00B1` | Dedicated Pause |
| **Stop** | `HID:0C:00B7` | Stop playback |
| **Fast Forward** | `HID:0C:00B3` | Fast Forward |
| **Rewind** | `HID:0C:00B4` | Rewind / Scan backward |
| **Next Track / Skip** | `HID:0C:00B5` | Skip Forward |
| **Previous Track** | `HID:0C:00B6` | Skip Backward |
| **Volume Up** | `HID:0C:00E9` | Increment Volume |
| **Volume Down** | `HID:0C:00EA` | Decrement Volume |
| **Mute** | `HID:0C:00E2` | Mute Audio |
| **Power Toggle** | `HID:0C:0030` | Power On / Standby |
| **Search / Assistant** | `HID:0C:0221` | Voice Search / AC Search |
| **Channel Up** | `HID:0C:009C` | Channel Increment |
| **Channel Down** | `HID:0C:009D` | Channel Decrement |
| **Guide** | `HID:0C:008D` | Program Guide (also what the built-in names `Menu`, `Settings` and `Guide` send) |
| **Info** | `HID:0C:01BD` | What the built-in name `Info` sends |

---

## 2. Keyboard & Navigation Controls (Usage Page `0x07`)
Used for directional navigation, text input, Enter, and system shortcuts.

### Navigation & Core Buttons
| Button / Function | HID Code | Description |
|:---|:---|:---|
| **Enter / Select / OK** | `HID:07:0028` | Keyboard Return / Enter |
| **Up Arrow** | `HID:07:0052` | Direction Up |
| **Down Arrow** | `HID:07:0051` | Direction Down |
| **Left Arrow** | `HID:07:0050` | Direction Left |
| **Right Arrow** | `HID:07:004F` | Direction Right |
| **Escape / Exit** | `HID:07:0029` | Escape / Cancel |
| **Backspace** | `HID:07:002A` | Backspace (alternative Back) |
| **Tab** | `HID:07:002B` | Tab key |
| **Space** | `HID:07:002C` | Spacebar |
| **Context Menu** | `HID:07:0065` | Application / Context Menu key |
| **Page Up** | `HID:07:004B` | Page Up |
| **Page Down** | `HID:07:004E` | Page Down |

### Numeric Keys
| Key | HID Code | Key | HID Code |
|:---|:---|:---|:---|
| **0** | `HID:07:0027` | **5** | `HID:07:0022` |
| **1** | `HID:07:001E` | **6** | `HID:07:0023` |
| **2** | `HID:07:001F` | **7** | `HID:07:0024` |
| **3** | `HID:07:0020` | **8** | `HID:07:0025` |
| **4** | `HID:07:0021` | **9** | `HID:07:0026` |

### Built-in Key Names
The code of a Bluetooth command (**HID Code or Script** in the editor) can be one of the key names below instead of a `HID:` code: the command `Seek Backward` with the code `comma` types a comma. The name of the command itself is then free text. Upper and lower case are the same, except for single letters.

Only when the code is neither a usable `HID:` code nor a key name does the Hub look the command's own name up in this list. A name that is not in the list either sends nothing.

| Key name | Sent as |
|:---|:---|
| `DirectionUp` / `ArrowUp` / `up`, `DirectionDown` / `ArrowDown` / `down` | `HID:07:0052`, `HID:07:0051` |
| `DirectionLeft` / `ArrowLeft` / `left`, `DirectionRight` / `ArrowRight` / `right` | `HID:07:0050`, `HID:07:004F` |
| `Select` / `OK` / `Enter` | `HID:07:0028` |
| `Back` / `Return` / `Exit` | `HID:0C:0224` |
| `Home` | `HID:0C:0223` |
| `Menu` / `Settings` / `Guide` | `HID:0C:008D` |
| `Info` | `HID:0C:01BD` |
| `Play`, `Pause`, `PlayPause` / `play_pause`, `Stop` | `HID:0C:00B0`, `HID:0C:00B1`, `HID:0C:00CD`, `HID:0C:00B7` |
| `SkipForward` / `NextTrack` / `next`, `SkipBack` / `PreviousTrack` / `prev` | `HID:0C:00B5`, `HID:0C:00B6` |
| `FastForward`, `Rewind` | `HID:0C:00B3`, `HID:0C:00B4` |
| `VolumeUp` / `vol_up`, `VolumeDown` / `vol_down`, `Mute` | `HID:0C:00E9`, `HID:0C:00EA`, `HID:0C:00E2` |
| `PowerToggle` / `power` | `HID:0C:0030` |
| `ChannelUp` / `ch_up`, `ChannelDown` / `ch_down` | `HID:0C:009C`, `HID:0C:009D` |
| `red`, `green`, `yellow`, `blue` | `HID:0C:0069`, `HID:0C:006A`, `HID:0C:006C`, `HID:0C:006B` |
| `0` to `9`, `Number0` to `Number9` | the codes of the Numeric Keys table |
| `escape` / `esc`, `backspace`, `tab`, `space` | `HID:07:0029`, `HID:07:002A`, `HID:07:002B`, `HID:07:002C` |
| `insert`, `delete`, `keyboardhome`, `end`, `pageup`, `pagedown`, `capslock` | `HID:07:0049`, `HID:07:004C`, `HID:07:004A`, `HID:07:004D`, `HID:07:004B`, `HID:07:004E`, `HID:07:0039` |
| `minus`, `equal`, `leftbracket`, `rightbracket`, `backslash` | `HID:07:002D`, `HID:07:002E`, `HID:07:002F`, `HID:07:0030`, `HID:07:0031` |
| `semicolon`, `apostrophe`, `grave`, `comma`, `period`, `slash` | `HID:07:0033`, `HID:07:0034`, `HID:07:0035`, `HID:07:0036`, `HID:07:0037`, `HID:07:0038` |
| `F1` to `F12` | `HID:07:003A` to `HID:07:0045` |
| one letter, `a` to `z` | `HID:07:0004` to `HID:07:001D` (an upper-case letter is sent with Shift) |
| `0x` and a hexadecimal number, for example `0x0221` | that Consumer usage |

A keyboard name can carry modifiers in front: `ctrl+`, `shift+`, `alt+` and `win+` (also written `gui+` or `cmd+`), for example `ctrl+c`.

In the app, the code field of a Bluetooth command (Add command, Custom code, and editing a saved command) has Ctrl, Shift, Alt and Win toggles that write these prefixes and show the chord sent ("Sends Ctrl+Shift+T"). Turning one on for a keyboard `HID:07:<usage>` code the Hub has a name for replaces the code with that name (`HID:07:0017` with Ctrl becomes `ctrl+t`), because a `HID:` code is sent without modifiers. A consumer (media) key, a PS3 key, a script, or a keyboard usage without a name takes no modifiers. Neither does a command of an infrared device linked to a host: such a device sends Bluetooth only for a code that starts with `HID:`.

### Scripts
A code that starts with `BT:SCRIPT:` is a script of one or more lines, one step a line:

- `TEXT words` types the words (at most 240 bytes; a character outside plain ASCII takes more than one).
- `KEY name` taps a key: a name from the list above or a `HID:` code.
- `WAIT ms` waits 0 to 10000 ms.

Empty lines and lines that start with `#` are skipped. The Hub checks the whole script first: with a line that is none of these it sends nothing. A press runs the script once, also while the key stays held, and 35 ms pass between two steps. The Hub does not wait for the script: the next step of an activity starts while it runs. One script at a time runs on a host, and four on all hosts together; a press that would start another one meanwhile is refused. A script has at most 1013 bytes: a save (`command-save`, `commands-batch` or the `commands` list of `device-save`) refuses a longer one, or one with a bad line. An import or a restored backup is not checked; a script with a bad line in it is refused when it is pressed.

Each step waits until it went out to the host, and the script stops at the first one that did not (the log has the line and the reason). When the host is not connected, the Hub connects it at the first step. A `KEY` waits for that, so a script that starts with a `KEY` also runs on a host that was asleep (when the Hub already keeps another key for that host, the script sends its own about 2 seconds after the host connected); a `TEXT` does not wait, and a script that starts with one stops there. A script that is cancelled while its `KEY` waits sends nothing more, but that key itself, like any key for a disconnected host, still goes out when the host connects within 10 seconds.

---

## 3. Special Device Actions
A command with one of the names below is not a key. It tells the Hub to open or close the Bluetooth link to the host of the device the command belongs to. The Hub looks at the command's name, not at its value, and acts once per tap or press.

| Action | Command name | Description |
|:---|:---|:---|
| **Connect** | `Connect` or `BT_CONNECT` | Connects (or reconnects) the Hub to the Bluetooth host of this command's device |
| **Disconnect** | `Disconnect` or `BT_DISCONNECT` | Closes the link to the Bluetooth host of this command's device |

### Removing a paired host
**Forget** next to a host in the web UI's Bluetooth host list (or `POST /api/bt-forget-host`,
admin only, see [API.md](API.md)) removes the host for good: its link key, its link, its entry in the
host list, and the link of every device that used it. Bluetooth must be on. Those devices then send
their keys to the default host (the last host paired), which can be another TV or box: link them to
another host or pair them again. Also remove the Hub ("Harmony Keyboard") from the host's own
Bluetooth list. A forgotten host can only come back through a new pairing in pairing mode.
Disconnect only closes the link; the host stays paired and reconnects.

---

## 4. Mouse & Pointer Controls (Report ID `0x03`)
Hub presents a composite HID device: Keyboard (Report 1), Consumer (Report 2), and Mouse (Report 3).

### Direct FIFO Commands (`/tmp/bthid_input`)
- `MOUSE <btn_mask> <dx> <dy> [wheel]` — Send pointer move or click (`btn_mask`: bit 0=Left, bit 1=Right, bit 2=Middle).
- `MOUSE_MOVE <dx> <dy>` — Move relative pointer coordinates (-127 to 127).
- `MOUSE_CLICK <left|right|middle>` — Quick button tap with auto-release after 40ms.
- `MOUSE_DOWN <left|right|middle>` — Hold mouse button down.
- `MOUSE_UP <left|right|middle>` — Release mouse button.
- `MOUSE_WHEEL <steps>` — Vertical scroll wheel step (+1 up, -1 down).

Movement and wheel values outside -127 to 127 are limited to that range. A button held with `MOUSE_DOWN` is released by the Hub after 10 seconds without another mouse report. A line `TARGET <bluetooth address>` in front of a command selects the host that gets it. The same pipe takes the key commands the Hub uses itself: `KBD <hex usage>` and `CONSUMER <hex usage>` (tap), `KBD_DOWN <hex usage>` and `CONSUMER_DOWN <hex usage>` (held until `RELEASE` or `CONSUMER_UP`), `KEY <name>`, `KEYDOWN <name>` and `KEYUP <name>` (the [Built-in Key Names](#built-in-key-names)), `TEXT <text>` and `RAW <hex bytes of a report>`.

### HTTP & WebSocket API
- **HTTP**: `POST /api/bt-mouse` (also `POST /api/v1/bt/mouse`) with JSON:
  ```json
  {"dx": 10, "dy": -5, "buttons": 0, "wheel": 0, "action": "move"}
  ```
  `action` is `click`, `down` or `up` (with `button`: `left`, `right` or `middle`; `left` when absent), `wheel` (with `wheel`), or anything else for a move with `dx`, `dy`, `buttons` (button mask) and `wheel`. Optional `target`: the Bluetooth address of the host that gets the report. A `target` that is not a Bluetooth address, or a `button` that is not a plain name, is answered with `400`. The answer is `{"ok": true}` when the command was handed to the Bluetooth daemon, else `{"ok": false}`.
- **WebSocket**: `{ "action": "bt_mouse", "dx": 10, "dy": -5, "mouseAction": "move" }`. The fields are the same, with the mouse action in `mouseAction`. The reply has error `503` when the Bluetooth stack is not running.

---

## 5. Physical BLE Remotes (e.g. Homatics B25)
Harmony Hub also operates as a BLE central host to receive inputs from paired physical Bluetooth Low Energy remotes (such as the Homatics B25), mapping physical buttons to activities and device commands.

> [!NOTE]
> **Sleep & Wake Reconnection**:
> When a BLE remote is in low-power sleep mode, the first button press wakes up the remote's radio and initiates reconnection to the Harmony Hub. On the Homatics B25, this first press will be dropped and show a red light indicator. The second button press will register and execute normally once the BLE remote finishes reconnecting.

---

## 5a. PlayStation 3 (BD Remote Control profile)
A PlayStation 3 is paired with the profile `ps3` (web UI: Pairing Mode, "Pair as" PlayStation 3;
`POST /api/bt-pairing` with `"profile": "ps3"`). The Hub then pairs as Sony's BD Remote Control,
with the stock firmware's HID record for its `ps3` device type: the PS3 lists it as "BD Remote Control"
under Settings > Accessory Settings > Manage Bluetooth Devices > Register New Device. That host
keeps the profile; every other host stays a keyboard.

The profile is for a PlayStation 3 only. A PlayStation 5 pairs with it too (Secure Simple
Pairing, no PIN request) but drops every BD Remote report, so nothing happens on a key. Other
hosts (TVs, streaming boxes, PCs) use the default keyboard profile. Waking a PS5 is the
`ps5-wake` plugin's job (see [PLUGINS.md](PLUGINS.md)).

A key for a PS3 host goes out as the remote's report (layout of Linux `drivers/hid/hid-sony.c`).
A command can name the remote's key in three ways:

| Command value or name | Sent as |
|:---|:---|
| `PS3:<hex>`, for example `PS3:43` | that BD Remote key code |
| a BD Remote key name (any case): `PS`, `Triangle`, `Circle`, `Cross`, `Square`, `Start`, `SelectButton`, `L1`, `R1`, `L2`, `R2`, `L3`, `R3`, `TopMenu`, `PopUpMenu`, `Eject`, `Display`, `Time`, `Clear`, `Subtitle`, `Audio`, `Angle`, `StepBack`, `StepForward`, `Return`, `Enter`, `Red`, `Green`, `Yellow`, `Blue`, `0`-`9` | that key |
| a keyboard or consumer key | the remote's key of the same meaning, where it has one |

Translated keyboard and consumer keys: arrows, Enter (also `Select`/`OK`), Escape and Backspace
(Return), Home and Power (PS), Menu (Pop Up Menu), digits, Play, Pause, Play/Pause (Pause),
Stop, Next, Previous, Fast Forward, Rewind, Eject, Info (Display), the colour keys and Back
(Return). Keys the remote does not have (volume, mute, letters, the mouse) are dropped.
`PS3:<hex>` codes go only to a host paired with the PS3 profile; for any other host they are
dropped and hub-btstack.log names the host ("has no PlayStation 3 profile saved").

Codes: `1`-`9` `00`-`08`, `0` `09`, Enter `0B`, Return `0E`, Clear `0F`, Eject `16`, Top Menu `1A`,
Time `28`, Previous `30`, Next `31`, Play `32`, Rewind `33`, Fast Forward `34`, Stop `38`, Pause
`39`, Pop Up Menu `40`, PS `43`, Select `50`, L3 `51`, R3 `52`, Start `53`, Up `54`, Right `55`,
Down `56`, Left `57`, L2 `58`, R2 `59`, L1 `5A`, R1 `5B`, Triangle `5C`, Circle `5D`, Cross `5E`,
Square `5F`, Step Back `60`, Step Forward `61`, Subtitle `63`, Audio `64`, Angle `65`, Display
`70`, Blue `80`, Red `81`, Green `82`, Yellow `83`.

### PIN pairing
Hosts with legacy PIN pairing (a PS3 registering the Hub as a keyboard, older PCs) get PIN `0000`
first. A host that refuses it shows the web UI's "did not accept PIN 0000" notice: start the
pairing again on the host, then type the code it shows into the field that appears and press
Send code (`POST /api/bt-pairing-pin`, see [API.md](API.md)).

## 5b. HID pages per host
A host paired with the keyboard profile gets the keyboard (Report ID `0x01`), the consumer
control (remote/media keys, `0x02`) and the mouse (`0x03`) by default. The pages can be chosen
when pairing (web UI: the Pages checkboxes next to "Pair as"; `POST /api/bt-pairing` `pages`) and
changed for a known host (web UI host list; `POST /api/bt-connect` `pages`). The Hub then offers
only those collections in its SDP record and class of device (remote control when only the
media page is left), and sends only their reports:

| Key for a missing page | Sent as |
|---|---|
| Keyboard Up / Down / Left / Right (`52`/`51`/`50`/`4F`) | Consumer Menu Up / Down / Left / Right (`42`–`45`) |
| Keyboard Enter (`28`) | Consumer Menu Pick (`41`) |
| Keyboard Escape (`29`) | Consumer AC Back (`224`) |
| Keyboard Volume Up / Down / Mute (`80`/`81`/`7F`) | Consumer Volume Up / Down / Mute (`E9`/`EA`/`E2`) |

The table works both ways. Other keys (letters, typed text, Play/Pause on a keyboard-only host)
and mouse reports to a host without the mouse page are dropped. Hosts read the SDP record while
they pair and keep it: a change shows on the host itself only after it pairs again, and a page the
host did not pair with cannot be switched on without a new pairing. The choice is kept per host
in `/data/harmony/bt_host_profiles`: `<addr> <paired pages> [<pages on>]`, for example
`<addr> kbd+media media` (paired with both, the keyboard switched off).

---

## 6. Official Specification Reference
For the usage definitions of the two pages the Hub sends (Keyboard `07` and Consumer `0C`, in the ranges given at the top) and of all other pages, consult the official standard:
- [USB Implementers Forum: HID Usage Tables v1.5](https://usb.org/document-library/hid-usage-tables-15)


