# Now Playing and Media Sources

Design document, version 0.1 (2026-12-21). Status: proposed (roadmap task 1.5,
[discussion #359](https://github.com/Harmony-NG/harmony-ng/discussions/359)),
merging the design of `#359`, the core contract already landed in `#944`
(`device_state_media`), the Remote Now Playing UI in draft `#946`, and the
band/folding ideas from closed issue `#787`.

`docs/API.md` sections 13.4 and 13.5 define the implemented `#944` fields;
this document specifies the remaining contract and remote protocol so Hub
firmware, remotes, the web UI, `ha-harmony-ng`, and Media Source plugins
(`Harmony-NG/harmony-ng-plugins#66` and future sources) target one design
before any further implementation merges.

## 1. Goal and Architecture

Show what is playing on the Hub's touch remotes and web UI, and control it
through one platform-neutral contract. All service logins, API polling, and
protocol specifics stay in plugins or Home Assistant; the Hub owns state
selection, control routing, watch notifications, cover fetching, and RF
framing.

```text
 Music Assistant / Sonos / Apple TV / Spotify / HA media_player
           |                             ^
           | device_state reports        | standard controls + media_watch
           v                             |
 +------------------------------------------------------------------+
 |  Hub (hub_daemon)                                                |
 |  device_state (#944 + shuffle/repeat/cover/controls)             |
 |  mediaDevice selection + fallback | control router | media_watch |
 |  async cover fetcher + bounded RAM cache (/tmp/media_covers)     |
 +------------------------------------------------------------------+
     |                  |                    |                 |
     v                  v                    v                 v
  hub_rf            Web UI / App         REST + WS         MQTT
  RF 0x3F (cap 0x08)  card + cover     /api/media/*     <base>/device_state
  RF_MSG_ICON_* (t=3)                  device_state
     |
     v
  Touch remote: Activity card (Hero / Docked Bar) -> Now Playing screen
```

### What `#944` already merged vs. what this design adds

| Piece | Status |
|---|---|
| Optional `title`, `artist`, `album`, `elapsed`, `elapsedAt`, `duration` on `device_state` (`docs/API.md` 13.4/13.5, `docs/PLUGINS.md`), capability `device_state_media`, lazy `ds_media_t` storage, >2 s jump suppression | **Merged (`#944`)** |
| `shuffle`, `repeat`, `cover` / `coverHash`, `controls` on `device_state` | Proposed here (section 2) |
| 13 standard controls, `POST /api/media/control`, WS/MQTT actions, hard-key rules | Proposed here (section 3) |
| Activity `mediaDevice` override + multi-device fallback priority | Proposed here (section 4) |
| `media_watch` on/off notification for rate-limited polling | Proposed here (section 5) |
| Cover art fetch, resize, bounded RAM cache, `RF_MSG_ICON_*` type `3` | Proposed here (section 6) |
| RF protocol `0x3F` + `VERSION_REPORT payload[7]` bit `0x08`, anti-flooding, Latin Extended-A folding | Proposed here (section 7) |
| Activity Hero/Docked card + dedicated Now Playing screen | Proposed here (section 8) |

## 2. State Model (`device_state` Extensions)

A device's media session **is** its `device_state` entry — there is no
separate `media` datagram or `/api/media` store. Reports keep using the
single `playing` (`playing` / `paused` / `idle` / `null`) vocabulary, single
1/s per-reporter rate limit, 30 s heartbeat, 90 s monotonic stale expiry, and
RAM-only storage (`docs/API.md` 13.4).

### Existing fields (from `#944`, unchanged)

- `playing`: `"playing"`, `"paused"`, `"idle"`, or `null`
- `app`: UTF-8 string up to 32 bytes, or `null`
- `volume`: `0.0`..`1.0`, or `null`
- `muted`: `bool`, or `null`
- `title`, `artist`, `album`: UTF-8 strings up to 127 bytes each (no C0/DEL/C1 control chars), or `null`
- `elapsed`, `duration`: integer seconds `0..2147483647`, or `null` (`duration` may be `null` for live streams/radio; `elapsed` is not clamped to `duration`)
- `elapsedAt`: output-only Hub wall-clock ms stamped when `elapsed` is stored (`null` when `elapsed` is `null` or clock is unset)

### New optional fields (in `states[]` reports and output)

All new fields live inside the lazy `ds_media_t` struct allocated only when a
device reports at least one media field, keeping memory cost near zero on
32 MB Hubs without media devices.

| Field | Direction | Type / Bounds | Meaning |
|---|---|---|---|
| `shuffle` | in/out | `bool \| null` | Whether shuffle is active |
| `repeat` | in/out | `"off" \| "one" \| "all" \| null` | Repeat mode |
| `cover` | in only | `http://` or `https://` URL, 1..512 bytes, no control chars, or `null` | Artwork URL for the Hub to fetch (section 6); never persisted to flash and not re-emitted raw to unprivileged clients |
| `coverHash` | out only | 16 lowercase hex chars (`uint64_t` truncated SHA-256 of fetched PNG) or `null` | Stable key for `GET /api/media/cover/<hash>` and `RF_MSG_ICON_*` type `3`; changes only when artwork changes |
| `controls` | in/out | array of unique control names from section 3, or `null` | Standard controls the device supports *right now*; absent/`null` means unknown (UI treats only advertised controls as available on Now Playing) |

Rules:
- Rejecting a single malformed optional field rejects only that device entry
  per `docs/API.md` 13.4 (other devices in the report are still applied).
- When `cover` changes to `null` or becomes invalid, `coverHash` resets to
  `null` on the next `device_state` update.
- Smooth `elapsed` updates (`<= 2 s` from extrapolated position) continue to
  suppress `device_state` events, MQTT republishes, and RF text frames.

## 3. Standard Controls and Routing

One fixed set of 13 standard control names serves plugins, Home Assistant,
remotes, and the web UI:

| Bit | Control | `value` semantics | Meaning |
|---:|---|---|---|
| 0 | `Play` | ignored (`0`) | Start playback |
| 1 | `Pause` | ignored (`0`) | Pause playback |
| 2 | `PlayPause` | ignored (`0`) | Toggle play / pause |
| 3 | `Stop` | ignored (`0`) | Stop playback |
| 4 | `Next` | ignored (`0`) | Next track / chapter |
| 5 | `Previous` | ignored (`0`) | Previous track / chapter |
| 6 | `SeekTo` | integer seconds `>= 0` | Seek to position |
| 7 | `SetVolume` | integer `0..100` | Set absolute volume percent |
| 8 | `VolumeUp` | ignored (`0`) | Step volume up |
| 9 | `VolumeDown` | ignored (`0`) | Step volume down |
| 10 | `Mute` | optional `0` (unmute), `1` (mute), or omitted/`-1` (toggle) | Mute control |
| 11 | `Shuffle` | optional `0` (off), `1` (on), or omitted/`-1` (toggle) | Shuffle mode |
| 12 | `Repeat` | optional `0` (off), `1` (one), `2` (all), or omitted/`-1` (cycle) | Repeat mode |

### Routing by device transport

1. **Plugin device (`plugin`):** send a standard command datagram to
   `/tmp/plugins/<id>.sock` (`docs/PLUGINS.md`) with `"command": "<Control>"`
   and `"value"` set per the table above (using `"action": "tap"` unless a
   held volume key sends `press`/`repeat`/`release`).
2. **Home Assistant device (`source: "ha"`):** send `ha_command` over the
   bridge WebSocket (`docs/API.md` 12.4) using the matching exported command
   for that control (with the existing auth and bridge-connected checks).
3. **IR / BT / HTTP / TCP devices (no metadata):** fallback to a device
   command with the exact standard name (`Play`, `Pause`, `PlayPause`, etc.)
   when present; otherwise answer `404`.

### API, WebSocket, and MQTT entry points

- **REST:** `POST /api/media/control` (`user` role) with JSON body:
  `{"device": "<id>", "control": "<Control>", "value": <int?>}`
  - Answers `200` (`{"ok": true}`), `400` (unknown control or out-of-range
    value), `403` (HA auth/origin rule), `404` (unknown device or unsupported
    control), `503` (plugin/bridge unavailable).
  - If `device` is omitted, targets the running activity's selected media
    device (section 4).
- **WebSocket:** action `media_control` with the same fields and `msgId`.
- **MQTT:** `<base>/cmd` action `media_control` (same auth rules as
  `device_state` / `ha_command`).

### Hard-key routing on remotes

- **Activity screen:** existing key bindings remain authoritative. On the
  Activity screen, unmapped hard keys behave as they do today unless the
  reviewer consensus on open question 4 prefers automatic fallback.
- **Dedicated Now Playing screen:** transport hard keys (`Play`, `Pause`,
  `Stop`, `Next`/`SkipForward`, `Prev`/`SkipBack`, `FastForward`/`Rewind`
  when mapped to `SeekTo`) route directly to the selected media device's
  standard controls when advertised in `controls`. Volume/Mute hard keys
  target the media device if it advertises `VolumeUp`/`VolumeDown`/`Mute`;
  otherwise they fall back to the running activity's existing volume/mute
  key bindings (e.g. an AVR in a TV + streamer activity).

## 4. Activity `mediaDevice` and Fallback Selection

Each activity gains an optional configuration field:

```json
"mediaDevice": "<deviceId>"
```

Saved via `POST /api/activity-save` and cleared when `null` or `""`.

Selection rule (`device_state_select_now_playing()`):

1. If `mediaDevice` is configured, its `device_state` entry is `available`,
   and `playing` is `"playing"` or `"paused"`, select it.
2. Otherwise (no `mediaDevice`, or it is unavailable/idle), evaluate all
   devices in `activity.deviceIds` that are `available` with `playing` in
   `{"playing", "paused"}`, ranked by:
   1. `"playing"` before `"paused"`;
   2. non-empty `title` before app-only (`title` empty, `app` non-empty);
   3. most recent media update (`value_ms`).
3. If no device matches, Now Playing is inactive (Hero card hidden; Docked
   Bar hidden; remote sends `RF_NP_STOPPED`).

This answers the multi-device case (a TV app and a speaker in one activity)
predictably: users can pin the preferred player while still getting sensible
automatic selection out of the box.

## 5. `media_watch` (Rate-Limit Protection)

Without watch signaling, rate-limited polling sources (such as Spotify or
cloud-backed players) would have to poll continuously even when nobody is
looking at a remote or web UI.

- **Plugin datagram** (sent to `/tmp/plugins/<id>.sock` with `MSG_DONTWAIT`):
  ```json
  {"type": "media_watch", "active": true, "devices": ["4"], "reason": "remote"}
  ```
  Plugins that do not inspect `type` ignore it cleanly. Push-based plugins
  (e.g. local TCP/WebSocket) may ignore `media_watch` or use it only to adjust
  heartbeat frequency; polling plugins should poll media metadata only while
  `active` is `true` and clear or stop active polling when `active` is `false`.
- **Home Assistant bridge WebSocket event:**
  ```json
  {"type": "media_watch", "active": true, "devices": ["12"]}
  ```
- **When `active` is `true`:** at least one watch consumer is present:
  - a capable touchscreen remote is awake on a running activity containing
    the device, **or**
  - at least one Web/App WebSocket client is connected (and not idle-hidden,
    if signaled).
- **Debounce:** activation is immediate (`active: true`); deactivation waits
  for a **30 s grace period** before sending `active: false` so brief remote
  sleeps or reconnects do not thrash APIs. Messages are sent only on
  transitions, on plugin start, and on bridge reconnect.

## 6. Cover Art Pipeline

1. **Fetch (Hub, off the main loop):** when a device reports a new `cover`
   URL, enqueue an asynchronous fetch worker (`hub_fetch`):
   - `http://` or `https://` only; refuse loopback, link-local, and
     non-HTTP schemes (SSRF guard; local LAN IPs allowed only when matching
     the device's own configured host or private LAN if explicitly allowed —
     final check matches existing `hub_fetch` policy);
   - max **512 KB** download, **5 s** timeout, at most 1 fetch in flight per
     device and 2 globally;
   - deduplicate by URL: unchanged URL skips re-fetch; failed fetch backs off
     and leaves `coverHash` `null` (remote falls back to source icon).
2. **Resize & encode:** decode JPEG/PNG and resize/center-crop to at most
   **120x120 px** (sized for Elite/Ultimate/Pro 2400 screens), PNG-encoded at
   `<= 16384` bytes (matching the `RF_MSG_ICON_*` transfer ceiling).
3. **Cache (RAM only):** store under `/tmp/media_covers/<coverHash>.png` —
   never written to flash. Bounded LRU cap: **4 entries** on 32 MB Hubs,
   **8 entries** on 64 MB Hubs.
4. **Serve to Web/Apps:** `GET /api/media/cover/<hash>` (`user` role,
   `Cache-Control: public, max-age=86400`, `404` if evicted or unknown).
5. **Send to remotes:** reuse `RF_MSG_ICON_START` (`0x26`) /
   `RF_MSG_ICON_CHUNK` (`0x27`) / `RF_MSG_ICON_END` (`0x28`) with icon type
   **`3`** (`media`), using the 16-hex `coverHash` as `id` (fits within
   `rf_icon_id_valid()`'s 19-char limit). Remotes store type-`3` files in RAM
   (`/tmp/media_covers/<id>.png`, bounded LRU) so track artwork never wears
   flash. ACK status `0x04` ("already have this icon") skips chunk transfer
   when the cover is already cached on the remote.

## 7. RF Protocol (`docs/HARMONY_RF_PROTOCOL.md` Coordination)

### Capability bit allocation (`VERSION_REPORT payload[7]`)

`payload[4..5]` are full (`0x8000` is `RF_CAP_BUTTON_LABELS`) and `payload[6]`
is `RF_LIBC_ID`. Byte `payload[7]` is shared across open proposals as
coordinated in `#875` and `#359`:

| `payload[7]` bit | 32-bit mask | Constant | Owner / proposal |
| :---: | :---: | :--- | :--- |
| `0x01` | `0x00010000u` | `RF_CAP3_IR_SEND` | `#682` (reserved) |
| `0x02` | `0x00020000u` | `RF_CAP3_UI_STATE` | `#351` / patykolak (reserved) |
| `0x04` | `0x00040000u` | `RF_CAP_HA_DEVICES` | `#875` (Home Assistant devices) |
| **`0x08`** | **`0x00080000u`** | **`RF_CAP_NOW_PLAYING`** | **This design (`#359` / `#946`)** |

Older remotes send a 7-byte `VERSION_REPORT` (zero-filled `payload[7]`), so
they never advertise `RF_CAP_NOW_PLAYING` and never receive `0x3F` or type-`3`
icon transfers. The Hub and remote widen stored `caps` from `uint16_t` to
`uint32_t`.

### Message opcode allocation

`0x37`–`0x39` are reserved for `#682`/`#351` and `0x3A`–`0x3E` are assigned to
`#875`. Now Playing uses **`0x3F` (`RF_MSG_NOW_PLAYING`)** (25-byte payload,
`payload[0]` = `part`):

| `part` | Direction | Layout (bytes `0..24`) |
| :---: | :---: | :--- |
| `0x00` `RF_NP_PART_TITLE` | Hub → Remote | `[0]=0x00 [1]=gen [2]=len [3..24]=text` (22 B) |
| `0x01` `RF_NP_PART_TITLE2` | Hub → Remote | `[0]=0x01 [1]=gen [2]=len [3..24]=text` (22 B; 44 B total) |
| `0x02` `RF_NP_PART_ARTIST` | Hub → Remote | `[0]=0x02 [1]=gen [2]=len [3..24]=text` (22 B) |
| `0x03` `RF_NP_PART_ARTIST2` | Hub → Remote | `[0]=0x03 [1]=gen [2]=len [3..24]=text` (22 B; 44 B total) |
| `0x04` `RF_NP_PART_APP` | Hub → Remote | `[0]=0x04 [1]=gen [2]=len [3..24]=text` (22 B) |
| `0x05` `RF_NP_PART_META` | Hub → Remote | `[0]=0x05 [1]=gen [2]=state [3]=device_idx [4]=flags [5]=repeat [6]=volume [7..8]=controls_mask(u16 LE) [9..12]=elapsed(u32 LE) [13..16]=duration(u32 LE) [17..24]=cover_hash(8 B)` — commits staged text for `gen` |
| `0x06` `RF_NP_PART_TIME` | Hub → Remote | `[0]=0x06 [1]=gen [2]=state [3]=flags [4]=repeat [5]=volume [6..9]=elapsed(u32 LE) [10..13]=duration(u32 LE)` — standalone delta without resending text |
| `0x80` `RF_NP_PART_CONTROL` | Remote → Hub | `[0]=0x80 [1]=device_idx [2]=control_id(0..12) [3..6]=value(i32 LE)` |

Field encodings:
- `gen`: wrapping `uint8_t` incremented whenever title, artist, app,
  `device_idx`, or `cover_hash` changes. Receiver discards text chunks whose
  `gen` does not match the staging buffer and commits atomically on `META`.
- `state`: `0` = stopped/idle, `1` = playing, `2` = paused.
- `flags`: bit 0 `HAS_ELAPSED`, bit 1 `HAS_DURATION`, bit 2 `HAS_VOLUME`,
  bit 3 `MUTED`, bit 4 `HAS_SHUFFLE`, bit 5 `SHUFFLE_ON`, bit 6 `HAS_COVER`,
  bit 7 `HAS_ALT_DEVICE` (more than one active media device in the activity).
- `repeat`: `0` = unknown/`null`, `1` = off, `2` = one, `3` = all.
- `volume`: `0..100` (valid when `HAS_VOLUME`).
- `controls_mask`: bit `n` matches section 3 (`0`=Play … `12`=Repeat).

### Anti-flooding and reconnect rules

- Skip screenless slots, slots without `RF_CAP_NOW_PLAYING`, and any slot
  with an active RF OTA or config push.
- Split UTF-8 strings strictly on codepoint boundaries across `TITLE`/`TITLE2`
  and `ARTIST`/`ARTIST2`.
- Suppress sends when metadata, state, volume/mute, shuffle/repeat, controls,
  `cover_hash`, and extrapolated elapsed (`<= 2 s`) are unchanged; send only
  `RF_NP_PART_TIME` when text and cover are unchanged.
- Send full cached track on `VERSION_REPORT`; on `SYNC_REQUEST`, send
  `RF_NP_PART_TIME` catch-up at most once every 15 s while playing.
- Clear remote state on `RF_MSG_ACTIVITY_SYNC` switching to `"-1"` or a
  different activity.

### Text sanitization and Latin Extended-A folding (`#787`)

The Hub keeps full UTF-8 unchanged in `device_state`. Because the remote's
compact built-in font covers Latin-1 only, `remote_rf_sync.c` sanitizes text
through `finish_display_label()` and folds Latin Extended-A characters and
typographic punctuation (e.g. `ł→l`, `ś→s`, smart quotes/dashes → ASCII)
before drawing so tracks render cleanly without increasing remote font flash.

## 8. Remote UI (Activity Card + Now Playing Screen)

1. **Activity Screen (glanceable, no mode switch required):**
   - **Hero Mode** when the running activity has no screen buttons (or in
     Carousel home layout), keeping bottom device rows (`38/34/29` px) with a
     subtle highlight bar and status glyph on the playing device.
   - **Docked Bar Mode** (46 px strip above the gesture pull handle) when
     screen buttons are configured.
   - Both modes show playback state, title/artist/app, progress (only when
     `duration` or `elapsed` is present — no false `"Live"` badge), avoid
     duplicating `title == app`, and include a compact volume/mute indicator
     (`M` when muted, from `#787`).
   - A 1 s dirty tick redraws only while the screen is awake, state is
     `playing`, and the Now Playing card/bar or screen is visible.
   - Tapping the card or docked bar opens the dedicated Now Playing screen.
2. **Now Playing Screen (full controls):**
   - Cover art (96–120 px from type-`3` RAM cache) or source icon fallback.
   - Title, artist, app, and scrubbable progress bar (tap/drag sends `SeekTo`
     only when `SeekTo` is in `controls_mask`).
   - Touch controls filtered to advertised `controls_mask`: `Previous`,
     `PlayPause` (or `Play`/`Pause`), `Next`, `Shuffle`, `Repeat`.
   - Volume/mute strip (falling back to activity volume device if the media
     device does not advertise volume controls).
   - Device switcher pill when `HAS_ALT_DEVICE` is set.
   - Optional setting (default **off**) to auto-open the Now Playing screen
     when the activity's media device transitions to `playing`.
3. **Host rendering:** extend `tools/remote_render` flags (`--np-state`,
   `--np-device`, `--np-title`, `--np-artist`, `--np-app`, `--np-elapsed`,
   `--np-duration`, `--np-volume`, `--np-muted`, `--np-cover`,
   `--np-controls`, `--np-screen`) for deterministic PR screenshots.

## 9. Web UI, Home Assistant, and Media Source Plugins

- **Web UI (`app/ui`):** Now Playing card consuming `device_state` WS events,
  `GET /api/media/cover/<hash>`, and `POST /api/media/control` (hidden when
  no active session exists).
- **Home Assistant (`ha-harmony-ng`):** maps `media_player` entity attributes
  (`media_title`, `media_artist`, `media_album_name`, `media_position`,
  `media_duration`, `shuffle`, `repeat`, `entity_picture`, `supported_features`)
  onto `device_state` fields and executes standard controls over `ha_command`.
- **Media Source plugins (`harmony-ng-plugins`):** declare
  `"capabilities": ["media_source"]` in `manifest.json`. First targets:
  `sonos-upnp` (`Harmony-NG/harmony-ng-plugins#66`), `apple-tv`,
  `music-assistant`, `spotify`, and a fixture-free demo source for testing.

## 10. Phasing

| Phase | Scope |
|---|---|
| **PR 0** | This design doc (`docs/NOW_PLAYING_DESIGN.md`) |
| **PR 1** | Hub core contract: `shuffle`/`repeat`/`cover`/`controls` in `device_state`, standard controls + `POST /api/media/control` + WS/MQTT, `mediaDevice` activity field + fallback selector, `media_watch` signals, `docs/API.md`, `docs/PLUGINS.md`, `docs/openapi.yaml` |
| **PR 2** | Cover pipeline (`hub_fetch` worker, resize/PNG, `/tmp/media_covers` LRU, `GET /api/media/cover/<hash>`, `RF_MSG_ICON_*` type `3` in RAM) |
| **PR 3** | RF `0x3F` + `RF_CAP_NOW_PLAYING` (`payload[7]` `0x08`), Remote Activity card (Hero + Docked Bar), Now Playing screen, `#946` rebased onto PR 1 & PR 2 |
| **PR 4** | Consumers: `sonos-upnp` (`harmony-ng-plugins#66`), `app/ui` Now Playing card, `ha-harmony-ng` `media_player` mapping |

`#946` stays in Draft until this spec merges and is updated to implement
PR 3 against the agreed contract.

## 11. Open Questions

1. **Bidirectional `0x3F` vs. two opcodes:** Keep `RF_NP_PART_CONTROL` as
   `0x80` under `0x3F`, or give Remote → Hub controls their own opcode
   (`0x40`) for symmetry with `RF_MSG_SLEEP_REQUEST`/`STATUS`?
2. **Cover storage on remotes:** `/tmp/media_covers/` (RAM, zero flash wear,
   lost on reboot) vs. `/cache/` (survives reboot)?
3. **`mediaDevice` scope:** Must `mediaDevice` be a member of
   `activity.deviceIds`, or may it name any Hub device (e.g. a Sonos speaker
   controlled alongside a TV activity)?
4. **Unmapped physical transport keys on Activity screen:** Stay unassigned
   unless mapped explicitly, or fall back to the selected media device's
   standard controls?
5. **Capability flags:** One `now_playing` capability announcing controls +
   `media_watch` + cover + `mediaDevice`, or separate capabilities (e.g.
   `media_controls`, `media_watch`, `media_cover`) on top of
   `device_state_media`?
6. **Hub image decoder/resizer:** Which lightweight JPEG/PNG decoder + resize
   dependency fits the 32 MB MIPS Hub flash and RAM budget best (e.g. minimal
   `stb_image` + `stb_image_write` compiled `-Os`, or a helper)?
