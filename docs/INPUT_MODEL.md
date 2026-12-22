# Harmony-NG Input Model (Phase 2)

This document defines the canonical lifecycle of a key press, hold, release, tap, long press, and double press from every input source to every output transport, together with command classes and device-level command macros.

## 1. Key & Command Actions

| Action | Origin / Meaning | Output Handling |
|---|---|---|
| `tap` | Discrete single actuation (synthetic press + release, e.g. UI tap, `POST /api/ir-send` default, numpad tap, short disambiguated tap) | Fires once. For IR, sends `pressMinRepeats` frames; for BT HID, sends atomic key/consumer tap (`40 ms` release); for one-shot transports, executes once. |
| `press` | Key-down event from a physical key, touch button, or explicit `action: "press"` | Starts the output action immediately (`repeatable`) or fires once (`fire_once`). |
| `hold` / `repeat` | Periodic heartbeat while key remains down (`300 ms` on Touch RF & `hw_hold`; `140 ms` after `350 ms` on Companion RF & BLE remotes) | For `repeatable` commands: extends IR hold (`HW_IR_HOLD_DEADLINE_MS = 600 ms`) or sends plugin `"repeat"` (`BT HID` repeats natively on host). For `fire_once` commands: **ignored (no-op)**. |
| `release` | Key-up event | Ends active IR hold (`IR_BLOB_FINISH`), releases held BT HID key (`RELEASE` / `CONSUMER_UP` / `KEYUP`), forwards `"release"` to plugins, and emits `button` release event. Ignored for `fire_once` outputs (other than emitting `button` release for physical keys). |
| `long_press` | Triggered when a key with a `longPress` binding is held >= `longPressMs` (default `500 ms`) | Executes the `longPress` binding. If the `longPress` target is a `repeatable` device command, subsequent `hold` frames repeat it and `release` ends it. |
| `double_press` | Triggered when a key with a `doublePress` binding receives a second `press` within `doublePressMs` (default `280 ms`) of the first `release` | Cancels the pending short tap and executes the `doublePress` binding (`press` -> `hold` -> `release` if held on second press, or `tap`). |

## 2. Disambiguation State Machine & Zero-Latency Rule

To keep navigation and volume keys responsive:
- **Zero-latency fast path**: If a resolved binding has **neither** `longPress` **nor** `doublePress`, `press` dispatches **immediately on key-down** with zero added delay.
- **Disambiguated path**: Only keys that bind `longPress` and/or `doublePress` defer the short action until threshold/release/timeout:

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> ShortActive: "press [no long & no double]"
    ShortActive --> ShortActive: "hold -> repeat (if repeatable)"
    ShortActive --> Idle: "release -> end hold"

    Idle --> PendingPress: "press [has long or double]"
    PendingPress --> LongActive: "elapsed >= longPressMs [has long] -> fire longPress"
    PendingPress --> WaitSecond: "release before longPressMs [has double]"
    PendingPress --> Idle: "release before longPressMs [no double] -> fire short tap"

    LongActive --> LongActive: "hold -> repeat longPress (if repeatable)"
    LongActive --> Idle: "release -> end longPress"

    WaitSecond --> Idle: "timeout >= doublePressMs -> fire short tap"
    WaitSecond --> DoubleActive: "2nd press before timeout -> fire doublePress"
    DoubleActive --> DoubleActive: "hold -> repeat doublePress (if repeatable)"
    DoubleActive --> Idle: "release -> end doublePress"
```

### Default Timings

| Parameter | Default | Range | Notes |
|---|---|---|---|
| `HW_HOLD_BEAT_MS` | `300 ms` | fixed | Repeat heartbeat from touch remotes and `hw_hold`. |
| Companion / BLE hold synth | `350 ms` start, `140 ms` repeat | fixed | Synthesized by `rf_keymap.c` / `bt_remote.c` while packet remains active. |
| `longPressMs` | `500 ms` | `200..2000 ms` | Configurable per key binding or slot config. |
| `doublePressMs` | `280 ms` | `150..800 ms` | Window after first `release` waiting for second `press`. |
| Duplicate press debounce | `90 ms` | fixed | `hw_action.c` drops duplicate `TAP`/`PRESS` on same command within `90 ms` (skipped when disambiguated `doublePress` runs a distinct command, or applies normally to identical commands). |
| Held key stale timeout | `2000 ms` | fixed | `rf_keymap.c` drops stale hold cache if no frame arrives within `2000 ms`. |
| Timed hold cap (`HW_HOLD_MAX_MS`) | `10000 ms` | `0..10000 ms` | Max `hold` duration on activity steps, macros, and `hw_hold`. |

## 3. Input Sources

| Input Source | Press / Hold / Release | Long Press / Double Press | Notes |
|---|---|---|---|
| **Touch RF Remotes** (Elite, Ultimate, 950, Pro 2400) | Hard keys (`RF_MSG_BUTTON_PRESS`), On-screen buttons (`RF_MSG_DEVICE_CMD_REQUEST`), Gestures (`SwipeUp`..`Tap`) | Hub-side disambiguator (`rf_keymap.c`) | On-screen buttons send `RF_CMD_FLAG_PRESS`/`HOLD`/`RELEASE` when `RF_CAP_LONG_PRESS` is reported. |
| **Screenless RF Remotes** (Companion, Smart Control) | HID Consumer/Keyboard reports -> Hub synthesizes `hold` & `release` | Hub-side disambiguator (`rf_keymap.c`) | Includes activity keys (`WatchTV`, `WatchMovie`, `ListenMusic`, `PowerOffActivity`). |
| **BLE Remotes** (B25, etc.) | GATT notifications -> `bt_remote.c` synthesizes `hold` & `release` | Hub-side disambiguator (`bt_remote.c`) | Supports `longPress` & `doublePress` in `bt_remote_map.json`, and key layers of its own or shared with an RF slot (API.md 6.7). |
| **HTTP REST** (`/api/ir-send`, `/ir/send`) | `action`: `tap` (default), `press`/`down`, `hold`/`repeat`, `release`/`up`, or `hold_secs` | Direct target selection or explicit `action` | `live: true` skips inter-device/inter-key gaps. |
| **WebSocket** (`send_command`, `ir_send`) | `action` (`tap`/`press`/`hold`/`release`) or `hold_secs` / `num_repeats` | Same as HTTP / `hub_cmd` | Multi-command/repeated requests use `hub_mqtt_queue_commands_ref()`. |
| **MQTT** (`<base>/cmd`, `<base>/send_command`, `<base>/command/<dev>/<cmd>`) | `action` (`tap`/`press`/`hold`/`release`) or `hold_secs` (`hold` defaults to `0.5 s` if `hold_secs` omitted) | Same as `hub_cmd` | Enforces `commandClass` (`fire_once` commands never repeat), except for a hold with a time of its own ("Timed holds" in section 4): `hold` without one is still a single tap there. |
| **Activity keys** (`POST /api/activity-key`, `POST /api/favorite`, `activity_key` and `favorite` on WebSocket and MQTT `<base>/cmd`) | `action` (`cmdAction`): `tap` (default), `press`, `hold`, `release` of a remote slot's key | None: the press binding only (`longPress` and `doublePress` never run) | Looked up by `rf_keymap.c` as the slot's physical key (layer, running activity, fallback entries, `numpadDevice`); the held key is the slot's, shared with its remote. API.md 4.12, 4.13. |
| **Logitech HBUS Shim** (`holdAction`) | `press`, `hold`, `release` | N/A (legacy protocol) | Routes through `hw_device_command_send_action()`. |

## 4. Command Classes (`commandClass`)

Every device command has an effective command class that governs how `PRESS`, `REPEAT`, and `RELEASE` behave across all inputs:

- **`repeatable`**: Holding the key repeats/sustains the command until `RELEASE`.
- **`fire_once`**: Holding the key fires the command **once** on `PRESS` (converted to `TAP`); subsequent `REPEAT` and `RELEASE` actions are no-ops.
- **`auto`** (default when `"commandClass"` is omitted or `"auto"`):
  - **Defaults to `fire_once`** for:
    - Device macros (`transport: "macro"` / `macroSteps`)
    - `HTTP` and `TCP` network commands
    - `BLE_ADV:` broadcasts
    - `MQTT` device pulses
    - `BT` `Connect` / `Disconnect` / `BT_CONNECT` / `BT_DISCONNECT`
    - Commands whose name is a toggle/power/input action (`PowerToggle`, `PowerOn`, `PowerOff`, `Mute`, `Input*`, `Toggle*`)
    - Commands named by an entry of the device's `inputs` (docs/API.md 3.2), whatever their name
  - **Defaults to `repeatable`** for:
    - Infrared commands (`ir`)
    - Bluetooth HID keys (`bt`)
    - Plugin commands (`plugin`) without a `fire_once` name heuristic
  - **Always `repeatable` here** for a Home Assistant command (a `HomeAssistant` device's
    command, or a Combined device's `ha` command, docs/API.md 12.3), whatever its name: its
    press, holds and release go to the bridge, where its own class decides (12.4: only a `step`
    command ticks while held, at most every 300 ms; any other is sent once on the press, and a
    hold or release sends nothing). An explicit `"commandClass"` still counts.

Users can override `"commandClass"` to `"repeatable"` or `"fire_once"` per command in the device editor (`devices.json`). Marking a **macro** `"repeatable"` re-runs the entire macro on each hold tick (every `300 ms` on touchscreen remotes), and marking an **HTTP/TCP** command `"repeatable"` queues one network request per hold tick.

**Timed holds.** The class is about a key somebody keeps pressed, on a remote or in a live client. A
hold with a time of its own (an activity or device sequence step with `hold`, a held macro step, Test
Live, `send_command` with `hold_secs` or `hold_ms`) was asked for, so it goes out as a hold whatever
the class, by default or set to `"fire_once"`: key down, kept down for that time, key up. A 2 s hold
of `PowerToggle` in a sequence puts an Apple TV to sleep, while the same key held on a remote still
fires once. The exceptions:
- A command that cannot be held (HTTP, TCP, an MQTT pulse, a `BLE_ADV:` broadcast, a macro, a
  Bluetooth script, `Connect` / `Disconnect`) is sent once, on the press. An explicit `"repeatable"`
  on an HTTP or TCP command, an MQTT pulse or a macro sends it again on every beat (300 ms).
- A Home Assistant command follows its own class (above); with an explicit `"fire_once"` it is sent
  once.
- `"action": "hold"` on `<base>/send_command` without a hold time: nobody asked for its 0.5 s, so the
  class decides and a `fire_once` command is a single tap.

## 5. Output Transport Matrix

| Output Transport | `TAP` | `PRESS` (`repeatable`) | `REPEAT` (`repeatable`) | `RELEASE` (`repeatable`) | `PRESS`/`REPEAT`/`RELEASE` (`fire_once`) |
|---|---|---|---|---|---|
| **Infrared (`ir`)** | `pressMinRepeats` frames | Start `ir_hold_thread` (`START` + `min_parts`) | Extend deadline (`+600 ms`); with `repeatPerHold`, also send one step once a step's length of silence has passed | Stop loop + `IR_BLOB_FINISH` | `TAP` on `PRESS`; no-op on `REPEAT`/`RELEASE` |
| **Bluetooth HID (`bt`)** | `KEY`/`KBD`/`CONSUMER`/`PS3` (`40 ms` auto-release) | `*_DOWN` (host repeats natively up to `10 s`) | No-op (host repeats) | `RELEASE`/`CONSUMER_UP`/`KEYUP` | `TAP` on `PRESS`; no-op on `REPEAT`/`RELEASE` |
| **Plugins (`plugin`)** | `"action": "tap"` datagram | `"action": "press"` datagram | `"action": "repeat"` datagram | `"action": "release"` datagram | `"action": "tap"` on `PRESS`; no-op on `REPEAT`/`RELEASE` |
| **HTTP / TCP (`http`, `tcp`)** | Single async request | Single async request | No-op | No-op | Same (always one-shot) |
| **BLE Adv (`BLE_ADV:`)** | Single `adv <hex>` | Single `adv <hex>` | No-op | No-op | Same (always one-shot) |
| **MQTT Device (`mqtt`)** | Pulse `"1"` then `"0"` | Pulse `"1"` then `"0"` | No-op | No-op | Same (always one-shot) |
| **Home Assistant (`ha`)** | One `ha_command` (waits for the result only for a REST, WebSocket or MQTT tap, 12.4) | One `ha_command` | Another `ha_command` only for a `step` command, one in flight, at most every 300 ms | Nothing sent; the held key ends | `TAP` on `PRESS`; no-op on `REPEAT`/`RELEASE` (only with an explicit `"commandClass"`) |
| **Device Macro (`macro`)** | Run `macroSteps` asynchronously | Run `macroSteps` asynchronously | No-op | No-op (unless explicitly cancellable) | Same (`fire_once` by default) |

The last column is for a key kept pressed. A timed hold of a `fire_once` command (section 4, "Timed
holds") goes by the `repeatable` columns on infrared, Bluetooth HID and plugins, and by the last one
on the other transports.

A held infrared key streams its repeat frames back to back until the release. On a device with
`repeatPerHold` (docs/API.md 3.2) it steps instead: after the press, a `REPEAT` sends one step
(the code's press at `pressMinRepeats` 0) when the transmitter has been quiet for at least the
length of one step since the last frame; one that comes sooner is dropped (it still extends the
deadline). So there is always at least a step's length of silence between steps, and a receiver
counts one press per step rather than a held key: for most codes (steps of 100 to 140 ms) that is
one step per heartbeat of a touch remote (300 ms), and one every other heartbeat of Companion and
BLE remotes (140 ms, "Default Timings" above) and of the web UI (180 ms). A code with a toggle bit
flips it at every step.

## 6. Device Command Macros (`macroSteps`)

A device command with `"transport": "macro"` and `"macroSteps": [...]` combines existing commands of **that same device** (including commands across different transports of a `Combined` device such as IR + BT + HTTP + TCP + Plugin + MQTT) with waits and hold durations:
- **Step types**:
  - `{"type": "command", "commandId": "<id>", "command": "<name>", "transport": "<tr?>", "plugin": "<pid?>", "hold": <0..10000 ms>, "stopOnError": <true?>}`
  - `{"type": "delay", "delay": <0..120000 ms>}`
- **Execution**: Non-blocking (`hw_macro.c`), ticked by `hub_daemon` alongside `orchestrator.c`, using `hw_hold` for `hold > 0`.
- **`stopOnError`**: the sequence ends at this step when its command could not be sent or its plugin replied `"ok": false` within 2 s (docs/API.md 3.5). The wait does not block the main loop. A held step is released as soon as its press is refused. When its command is deleted from the device, the sequence is cut off at this step. An activity that started the sequence goes on: it only starts sequences and does not wait for them or see how they end.
- **Duplicate filter**: a step is never dropped as a duplicate press (the 90 ms filter is for the pulses of a remote), so the same command twice in a row goes out twice.
- **Guards**: Maximum `32` steps per macro; macro-in-macro recursion is forbidden at sanitization and runtime.

## 7. Measuring Key Latency

The Hub times every key of an RF remote from the read of its RF packet to the moment its command
starts (the first infrared frame on the I2S bus, the line to `hub_btstack`, the HTTP or TCP
request), always on: `GET /api/latency` (docs/API.md 1.13). The keys are grouped by path, `fast`
(no `longPress` or `doublePress`: sent on key-down) or `disambiguated` (counted from the key-down,
so the long-press threshold or the double-press window shows in `rf`), and by transport.

1. `curl -X DELETE http://<HUB_IP>:8089/api/latency` (with `-H "Authorization: Bearer <TOKEN>"`
   when authentication is on).
2. Press the keys to measure, each a few times, with a pause between presses.
3. `curl http://<HUB_IP>:8089/api/latency`: `rf` is `hub_rf`, `send` is `hub_daemon` up to the
   start of the command, `total` both. `recent` lists the last keys of each group with their
   phases.

The radio link before `hub_rf` (the remote's own scan, its retries) and the time the code takes on
air are not included; neither are keys sent in dry run.
