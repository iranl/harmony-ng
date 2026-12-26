# Now Playing and Media Sources

Design document, version 0.5 (2026-12-25). Status: proposed
([discussion #359](https://github.com/Harmony-NG/harmony-ng/discussions/359); it has no roadmap
task yet, the tasks are added to `docs/ROADMAP.md` once this is agreed). It merges the design of
`#359`, the core contract already landed in `#944` (`device_state_media`), the remote's Now Playing
screens in draft `#946`, and the band and folding ideas from closed `#787`. Versions 0.2
to 0.5 take in the four reviews of `#959`.

`docs/API.md` 13.4 and 13.5 define the implemented `#944` fields. This document specifies the rest
of the contract and the remote protocol, so the Hub firmware, the remotes, the web UI,
`ha-harmony-ng` and the Media Source plugins (`Harmony-NG/harmony-ng-plugins#66` and later ones)
target one design before any further implementation merges. Nothing in it was run on a Hub or a
remote; section 11 lists what still has to be measured.

## 1. Goal and architecture

Show what is playing on the touch remotes and in the web UI, and control it through one
platform-neutral contract. Service logins, API polling and protocol details stay in plugins or in
Home Assistant. The Hub owns the state, the selection of the media device, the routing of controls,
the watch notices, the covers and the RF frames.

```text
 Music Assistant / Sonos / Apple TV / Spotify / HA media_player
           |                             ^
           | device_state reports        | standard controls + media_watch
           v                             |
 +------------------------------------------------------------------+
 |  hub_daemon                                                      |
 |  device_state (#944 + shuffle/repeat/cover/controls)             |
 |  selection (mediaDevice, fallback) | control router | media_watch|
 |  cover helper (fetch, decode, resize) + RAM cache                |
 +------------------------------------------------------------------+
     |                      |                    |              |
     | POST /api/rf/        v                    v              v
     | now-playing       Web UI / apps      REST + WS         MQTT
     v                   card + cover       /api/media/*      <base>/device_state
  hub_rf
  RF 0x3F, 0x48 (capability 0x08), RF_MSG_ICON_* type 3
     |
     v
  Touch remote: activity card (Hero / Docked Bar) -> Now Playing screen
```

### What `#944` merged and what this design adds

| Piece | Status |
|---|---|
| Optional `title`, `artist`, `album`, `elapsed`, `elapsedAt`, `duration` on `device_state` (`docs/API.md` 13.4, 13.5, `docs/PLUGINS.md`), capability `device_state_media`, lazy `ds_media_t`, events only for a jump of more than 2 s | **Merged (`#944`)** |
| `shuffle`, `repeat`, `cover` / `coverHash`, `controls` on `device_state` | Proposed (section 2) |
| 13 standard controls, `POST /api/media/control`, WebSocket and MQTT actions, hard keys | Proposed (section 3) |
| Activity `mediaDevice` and the choice among several devices | Proposed (section 4) |
| `media_watch`, so rate-limited sources poll only while someone looks | Proposed (section 5) |
| Covers: fetch, resize, RAM cache, `RF_MSG_ICON_*` type `3` | Proposed (section 6) |
| RF types `0x3F` and `0x48`, `VERSION_REPORT` `payload[7]` bit `0x08`, delivery rules, text folding | Proposed (section 7) |
| Activity card and Now Playing screen | Proposed (section 8) |

### Capability

One Hub capability, `now_playing` (`GET /api/status`, the snapshot's `hub.capabilities`), covers
all of it: the new state fields, the controls, `mediaDevice`, `media_watch` and the covers. It is
announced only when all of them work (section 10). A plugin or an integration checks it at start; a
Hub without it sends no `media_watch` and no marked controls (section 5).

## 2. State model (`device_state` extensions)

A device's media session **is** its `device_state` entry: there is no separate `media` datagram and
no `/api/media` store. Reports keep the `playing` vocabulary (`playing` / `paused` / `idle` /
`null`), the limit of one report a second per reporter, the 30 s heartbeat, the 90 s rule and the
RAM-only storage of `docs/API.md` 13.4.

### Existing fields (`#944`, unchanged)

- `playing`: `"playing"`, `"paused"`, `"idle"` or `null`
- `app`: UTF-8 text up to 32 bytes, or `null`
- `volume`: `0.0` to `1.0`, or `null`; `muted`: bool or `null`
- `title`, `artist`, `album`: UTF-8 text up to 127 bytes each without control characters, or `null`
- `elapsed`, `duration`: integer seconds, 0 to 2147483647, or `null`
- `elapsedAt`: output only, the Hub's wall clock in ms when `elapsed` was stored

### New optional fields

| Field | Direction | Type | Meaning |
|---|---|---|---|
| `shuffle` | in and out | bool or `null` | Shuffle is on |
| `repeat` | in and out | `"off"`, `"one"`, `"all"` or `null` | Repeat mode |
| `cover` | in only | `http://` or `https://` URL, 1 to 512 bytes without control characters, or `null` | The artwork for the Hub to fetch (section 6) |
| `coverHash` | out only | 16 lowercase hex characters, or `null` | The first 8 bytes of the SHA-256 of the resized PNG the Hub serves and sends (not of the fetched file, often a JPEG). The key of `GET /api/media/cover/<hash>` and the id of the RF transfer |
| `controls` | in and out | array of control names (section 3), or `null` | The standard controls the device takes right now. `null` or left out: not known. `[]`: none |

Rules:

- **A bad `cover` never costs the device its state.** 13.4 sends a rejected entry to `unknown`,
  power and input included. A `cover` that is too long, is not such a URL or is not text is
  therefore taken as `null`: the rest of the entry is applied and counted in `accepted`, and the
  answer names the device in `covers_dropped` (`{"device": "7", "error": "cover is not an http(s)
  URL of at most 512 bytes"}`), left out when none was dropped, as `inputs_dropped` is. A plugin's
  datagram has no answer, so there the Hub logs it, at most once a minute, without the URL.
- **Unknown names in `controls` are ignored**, and so is a name given twice. A reporter written for
  a later Hub with a 14th control keeps working on this one.
- A `shuffle`, `repeat` or `controls` of the wrong type rejects the entry, like every other field
  of 13.4.
- **`cover` is never given out:** not in `GET /api/device-state`, the event, the snapshot, MQTT, or
  a log line. A Home Assistant `entity_picture` carries a token in its query. `hub_fetch` prints the
  whole URL on stderr when it fails, so the cover helper discards that output and logs the device
  and the error only.
- `coverHash` is `null` from the moment `cover` changes until the new cover is ready, so a new
  title is never shown with the old cover. When the cover is ready (or `cover` becomes `null`) the
  entry is marked as changed and goes out with the next `device_state` event.
- `ds_media_t` is allocated when any of `title`, `artist`, `album`, `shuffle`, `repeat`, `cover` or
  `controls` is not `null` (today: `title`, `artist` or `album`), and freed when all are. A device
  with `controls` and no title has one; a Hub without media devices still pays nothing. The session
  held for an unwatched device (section 5) is a copy of its own and does not depend on it.
- A smooth `elapsed` (within 2 s of the extrapolated position) still sends no event, no MQTT
  message and no RF frame.

## 3. Standard controls and routing

13 control names serve plugins, Home Assistant, remotes and the web UI. `value` is an integer:

| Bit | Control | `value` | Meaning |
|---:|---|---|---|
| 0 | `Play` | none | Start playback |
| 1 | `Pause` | none | Pause playback |
| 2 | `PlayPause` | none | Toggle play and pause |
| 3 | `Stop` | none | Stop playback |
| 4 | `Next` | none | Next track or chapter |
| 5 | `Previous` | none | Previous track or chapter |
| 6 | `SeekTo` | seconds, 0 or more (required) | Seek to a position |
| 7 | `SetVolume` | 0 to 100 (required) | Set the volume in percent |
| 8 | `VolumeUp` | none | Volume one step up |
| 9 | `VolumeDown` | none | Volume one step down |
| 10 | `Mute` | `0` off, `1` on, `-1` or left out: toggle | Mute |
| 11 | `Shuffle` | `0` off, `1` on, `-1` or left out: toggle | Shuffle |
| 12 | `Repeat` | `0` off, `1` one, `2` all, `-1` or left out: the next of `off`, `one`, `all` | Repeat mode |

A `SeekTo` past a known `duration` is lowered to it.

### Which device command a control becomes

First the Hub checks the device's state: a control missing from a `controls` that is not `null` is
answered `404` and nothing is sent. When `controls` is `null` the control goes on. Then the route
follows the device's **`stateSource`**, that is, who reports it, not its transport: a Combined
device with IR commands and a plugin that reports it is controlled through that plugin.

1. **`plugin`, and the plugin declares `media_source`** (section 5): one command datagram
   (`docs/PLUGINS.md`) with the control in `command` as before and also in a new field `control`:
   `{"command": "Mute", "control": "Mute", "action": "tap", "value": -1, ...}`. `control` marks a
   standard control: with it `value` always has the meaning of the table and `-1` is sent for
   toggle. Without it `command` is the plugin's own command, whose `value` is 0 when none was given
   and whose `Mute` may well be a toggle.
2. **A `HomeAssistant` device**: an `ha_command` (`docs/API.md` 12.4) for the exported command
   whose `control` is this control (below). None: `404`.
3. **Every other device**: IR, Bluetooth, HTTP and TCP devices, a device whose state comes from
   Home Assistant while its commands do not, a plugin that does not declare `media_source`. It gets
   its own command of that name as a plain command, with the Hub's key aliases (`VolumeMute` and
   `Mute`). None: `404`. A control with a value (`SeekTo`, `SetVolume`, or `Mute`, `Shuffle` and
   `Repeat` with a value other than `-1`) has no such command: `404`.

`VolumeUp` and `VolumeDown` may be held: they take the `action` of 5.1 (`tap`, `press`, `hold`,
`release`). Every other control is a `tap`.

### Home Assistant: `control` in the catalog

A command's `name` cannot be used to find it. By 12.2 the Hub keeps the name a `key` was first
stored with, so devices that are already exported keep `SkipForward` when the integration starts to
say `Next`. A catalog command therefore gets an optional field `control`:

```json
{"key": "next", "name": "SkipForward", "label": "Next", "kind": "button", "class": "action",
 "control": "Next"}
```

- Its values are the control names above. The Hub ignores a name it does not know, and takes the
  first exported command when two have the same `control`. Names and bindings stay as they are.
- A Hub from before the field does not refuse the catalog: `check_cmd_fields()` checks only the
  fields it knows. (A new `kind` would be refused.)
- `control` is part of the comparison that decides whether a catalog changed (12.2, `changed`).

| Control | Exported as | What the Hub sends |
|---|---|---|
| `Play`, `Pause`, `PlayPause`, `Stop`, `Next`, `Previous`, `VolumeUp`, `VolumeDown` | `button` | the command, no value |
| `Mute` | `switch` | the command, no value: a toggle. `0` and `1` are answered `400` until 12.4 allows a value on a `switch` |
| `SetVolume` | `slider` (`Volume`) | `value / 100` |
| `SeekTo` | `slider`, 0 to 1 of the track's duration | `value / duration`. Without a known `duration`: `404`; the integration then leaves `SeekTo` out of `controls` |
| `Shuffle` | `select` with the options `off`, `on` | the option; for `-1` the other one, `on` when the state is `null` |
| `Repeat` | `select` with the options `off`, `one`, `all` | the option; for `-1` the next one, `one` when the state is `null` |

### REST, WebSocket and MQTT

- **`POST /api/media/control`** (`user` role): `{"device": "<id>", "control": "<Control>",
  "value": <int?>, "action": "<action?>", "live": <bool?>}`. Without `device` it goes to the running activity's
  selected media device (section 4), or, when none is selected, to the device its `mediaDevice`
  names (`404` when `mediaDevice` is left out or is `"none"`).

  | Status | When |
  |---|---|
  | `200` | sent (`{"ok": true, "device": "7"}`); for a `HomeAssistant` device, Home Assistant accepted it |
  | `400` | unknown control, a value that is missing, out of range or not an integer, another `action` |
  | `404` | unknown device, no media device, a control the device does not advertise or has no command for |
  | `503` | the plugin does not run, or the bridge is not connected |
  | `502`, `504`, `403`, `409` | a `HomeAssistant` device only, as 12.4 defines them: the integration refused, no answer in 2 s, authentication is off (12.1), the command is no longer exported |

  `live` is the field of 5.1: a person's press, checked and handed on, answered at once. For a
  `HomeAssistant` device the answer then does not wait for Home Assistant, so `502` and `504` do not
  occur.
- **The event** (`device_command`, section 14): `command` is the command that was sent, as for any
  other send, and the control's name for a marked control. A new field `control` names the control.
  The origin follows the sender: `remote` with `slot` and `button` for a hard key, `remote` with
  `slot` and no `button` for a touch control (`0x48`), `bt_remote`, `api` or `mqtt` otherwise.
  `hub_rf` gives `origin` and `slot` in the body, which the route takes only from the Hub itself
  (14.2).
- **`GET /api/media/now-playing`** (`user` role): the selection of section 4 and the whole
  `device_state` entry of that device: `{"ok": true, "activity": "5", "device": "7", "position": 42,
  "state": {...}}`; `device`, `position` and `state` are `null` when nothing is selected. `position`
  is `elapsed` as of this answer, counted on the Hub's monotonic clock; `null` when `elapsed` is.
  While the session of an unwatched device is held (section 5), `"held": true` is added, `state` has
  the held values in place of the entry's `null` ones, and `position` counts on from the held
  `elapsed` while the held state is `"playing"`, at most to `duration`.
- **`GET /api/media/cover/<hash>`** (`user` role): section 6.
- **WebSocket**: the action `media_control` with the fields of the REST body and `msgId`; `user`
  role, as its REST twin. `media_watch`: section 5.
- **MQTT**: the action `media_control` on `<base>/cmd`, with the rules of `ha_command` for a
  `HomeAssistant` device.

### Hard keys

One rule, for the RF remotes and the Bluetooth remote, on every screen but a device's page, and also
on a remote without a screen. The Hub applies it, so a remote sends its keys as it does today. The
process that looks the key up (`hub_rf`, `hub_btstack`) says that it is unbound, and `hub_daemon`,
which knows the media device, decides the rest:

- **A key the user bound keeps its binding.** "Bound" is the lookup of `POST /api/activity-key`:
  the key layer, the activity, then the map's `"-1"`, `"default"` or only entry. What works today
  keeps working.
- **A key that lookup leaves unbound goes to the selected media device** (section 4) while that is
  playing or paused, when `controls` advertises the control:

  | Key (the Hub's name) | Control |
  |---|---|
  | `Play` | `Play`; else `PlayPause` while paused |
  | `Pause` | `Pause`; else `PlayPause` while playing |
  | `Stop` | `Stop` |
  | `SkipForward`, `SkipBackward` (smart keyboard) | `Next`, `Previous` |
  | `FastForward`, `Rewind` | `SeekTo` 10 s ahead or back, kept within 0 and `duration`; needs a known `elapsed` |
  | `VolumeUp`, `VolumeDown`, `VolumeMute` | `VolumeUp`, `VolumeDown`, `Mute` (toggle) |

- **`"unbound": true`** marks such a key, in the event of the key channel (`hub_key_channel.h`) and in
  `POST /api/button-press` of the Bluetooth remote. It is set only when the lookup found no binding.
  A key of a device's page never has it, nor has a key bound to an activity, to the Sleep Timer or to
  `now_playing`: their events carry no `deviceId` either, so a missing command does not say
  "unbound". Only a marked key can go to the media device.
- A key counts as looking (section 5) from the moment `hub_daemon` receives it, before this rule is
  applied. So the first press after a quiet time starts the watch and then waits for the report.
- A key is not guessed: with `controls` `null` or without the control it does nothing, as today.
- `FastForward` and `Rewind` seek once per press. The position is the extrapolated one, or for 3 s
  after a seek the position last asked for, so three quick presses move 30 s and not 10.
- `VolumeUp` and `VolumeDown` repeat while held. In an activity with an AVR the volume keys are
  bound to the AVR and stay there.
- **A key pressed on a device's page stays with that device**, as today: it runs that device's
  command, or nothing when it has none, and never goes to the media device. On the page of the TV
  `Play` must not start the speaker.
- `GET /api/activity-keys` lists these keys for the running activity only (not when `activity=`
  names another activity), while they would reach the media device, since their press runs
  something then. While a session is held (section 5) it uses the held `controls`, as the card
  does, though a press still waits for the report. With `detail=1` their binding is `{"kind":
  "media_control", "deviceId": "7", "command": "Pause"}`.
- `POST /api/activity-key` answers such a key with `kind` `media_control`, the `deviceId` and the
  control in `command`, instead of `unbound`. It answers after the decision, also when the key had to
  wait for a report (at most 3 s, section 5): a client tries another key after `unbound`. A waiting
  key dropped without a decision because a newer key took its place, or because the activity changed
  or ended, answers `200` with `kind` `none`, as a layer key does during an activity switch.
  `unbound` is answered only once the decision was made and found no control, including when no
  report arrived in the 3 s.

**A key that opens the screen.** `{"action": "now_playing"}` on a hard key, a screen button or a
favourite opens the remote's Now Playing screen, as `{"action": "sleep_timer"}` opens the Sleep
Timer. It is sent in `RF_MSG_BUTTON_LIST_CHUNK` with `payload[24]` `0x06` (`RF_ATYPE_NOW_PLAYING`),
only to remotes with `RF_CAP_NOW_PLAYING`, and with the Sleep Timer key's rules for hard keys and
for older remotes. A key of the fallback layout takes one entry per activity. Both kinds share the 24
entries of `RF_SLEEP_TRIGGERS_MAX`: the Sleep Timer keys go first, and a `now_playing` key that finds
no room is left out with a log line.

## 4. The activity's media device

An activity gets an optional field, saved with `POST /api/activity-save`:

```json
"mediaDevice": "<deviceId>"
```

- **Left out: automatic.** The Hub chooses among the activity's devices (below).
- **A device id**: that device and no other. It may be any device of the Hub, also one outside the
  activity's `deviceIds` (a speaker that plays next to a TV activity).
- **`"none"`: Now Playing is off for this activity**: no card, no bar, no hard keys to a media
  device, no `media_watch` and no covers for its sake. An AVR is part of almost every activity, and
  with a console or the radio its state is only noise. A device whose id is `none` cannot be chosen.
- A save that names a device that does not exist is refused (`400`). Left out, the field keeps its
  value; `null` or `""` clears it (automatic). An import clears the field,
  with a log line, only when the Hub does not have that device **after** the import: a Hub with Home
  Assistant devices keeps its own ones and ignores the file's.
- For `device-delete` a device named here counts as a reference, as `numpadDevice` does
  (`docs/API.md` 3.3): the delete is refused while an activity names the device.
- **The editor helps with keys that are already bound.** A bound key never goes to the media device
  (section 3), so in an activity such as "Music" the choice alone would change nothing. When the
  user picks a `mediaDevice` and the activity itself binds `Play`, `Pause`, `Stop`, `SkipForward`,
  `SkipBackward`, `FastForward` or `Rewind`, the editor lists those keys and offers to clear them.
  They stay unless the user agrees. Volume keys are not in the offer: they often belong to an AVR. A
  key bound in the fallback layout is only named, since other activities use it too.

Selection (`device_state_select_now_playing()`), for the running activity:

1. **`mediaDevice` names a device: it is the only candidate.** It is selected while it is
   `available` and `playing` is `"playing"` or `"paused"`; otherwise nothing is. A user who chose the speaker does
   not get the TV app on the card when the speaker stops.
2. **`mediaDevice` is left out:** of the devices in `deviceIds` that are `available` and playing or
   paused, the first by
   1. `"playing"` before `"paused"`;
   2. a `title` before none;
   3. the most recent change of `playing`, `title`, `artist` or `app`;
   4. the order of `deviceIds`.
3. `mediaDevice` is `"none"`: nothing is selected.
4. Nothing selected: the card, the bar and the Now Playing screen show no session.

The time in 2.3 is a new one per entry (`media_ms`), set only when one of those four fields
changes. `value_ms` cannot be used: it moves with every report, so two reporters' heartbeats would
switch the card back and forth. The comparison is with the last value that was not `null`, so a
source that polls does not become the newest only because somebody looked (section 5). The selection
is computed again only when an input of this rule changes.

While a session is held for a device (section 5), this rule uses the held `playing` and `title` for
that device in place of the stored `null`s and leaves its `media_ms` alone (since a `null` report
does not move it). The held device therefore stays a candidate when another device's report runs the
selection again, and loses only to a device that would also beat it with its real state.

A `mediaDevice` that reports no state (an IR device, `stateSource` `assumed`) is never selected: no
card, no hard keys. `POST /api/media/control` without `device` still reaches its own commands
(section 3).

## 5. `media_watch`

Rate-limited sources (Spotify, other cloud services) must not poll while nobody looks. The Hub says
when somebody does.

### Who counts as looking

- **A remote**: a slot with `RF_CAP_NOW_PLAYING` whose screen is on while an activity runs. No frame
  says that a remote went to sleep, but its quick `RF_MSG_SYNC_REQUEST` tells: `remote_ui` sends one
  every 800 ms with the screen on, every 10 s on the cradle and every 60 s in light standby with it
  off. A slot counts from the second request within 2 s until 3 s have passed without one. The
  Hub's screen timeout is not used: with a long one the cradle's 10 s requests would count.
- **A key**: any remote's key counts for 30 s while an activity runs, also one that is bound, so a
  remote without a screen can use section 3's rule. `hub_daemon` gets every key already, on the key
  channel and with `POST /api/button-press`. The first press after a quiet time may come before the
  source has reported: "The gap after a quiet time" below.
- **An app page that says so**: the WebSocket action `media_watch` with `{"active": true, "device":
  "<id>?"}` (`user` role), renewed every 60 s while the page is visible, ended by `{"active":
  false}`, by a closed connection, or after 90 s without a renewal. A connection alone never counts:
  the Home Assistant bridge and plugins that follow `config_changed` hold one for good.

### What is sent

To a plugin, on its socket with `MSG_DONTWAIT`:

```json
{"type": "media_watch", "plugin_id": "sonos-upnp", "active": true, "devices": ["4", "7"], "ts": 123456789}
```

- `devices`: the receiver's own devices among those section 4 can select in the running activity
  (its `deviceIds`, or only its `mediaDevice` when that names one, or none for `"none"`) and the
  devices apps named. `active` is `false`, with `devices` `[]`, when that list
  is empty or nobody looks.
- Sent at once when `active` becomes `true` or the list changes, and 30 s after the last one stopped
  looking when it becomes `false`.
- **Repeated**: every 60 s while `active`, and once when the plugin starts. A plugin that has heard
  nothing for 150 s takes it as `false`. So a datagram lost to a full queue costs at most a minute
  of a stale card, or 150 s of polling.
- The Home Assistant bridge gets no `media_watch`: Home Assistant already tracks its entities, so
  `ha-harmony-ng` reports the media fields all the time (section 9). The hold below therefore
  applies only to plugins that declare `media_source`.

### How `hub_daemon` learns that a remote is looking

Only `hub_rf` sees `RF_MSG_SYNC_REQUEST`, and `hub_daemon` sends the notices. `hub_rf` posts to the
loopback route **`POST /api/rf/media-watch`** of `hub_daemon` (internal, as
`POST /api/rf/status-changed`, but with no event for clients): `{"slots": [1, 3]}`.

- `slots`: the slots that count as looking. Posted when the list changes and once when `hub_rf`
  starts. A post that is not answered with `200` is sent again every second, with the list of that
  moment, as for `POST /api/rf/status-changed`: otherwise a lost post that empties the list would
  keep a source polling until a remote is used again.
- `hub_daemon` reads the list from `hub_rf` (`GET /api/rf/media-watch`, `404` through the
  `/api/rf/*` proxy as the other internal routes) when it starts itself. It drops the list when
  `hub_rf` stops.
- Keys are not in it: they reach `hub_daemon` on their own way (above).

### The gap after a quiet time

A source that polls says `null` while nobody looks (below). Taken as it is, every pickup of the
remote would clear the card first, and the first `Pause` would do nothing. The Hub knows that it is
not watching such a device, so for one whose plugin declares `media_source`:

- **A `null` while the device is not watched** is stored, and `GET /api/device-state`, the event, the
  snapshot and MQTT give it out as any report. `hub_daemon` **holds the session**: a copy, in RAM, of
  the selected device's last `playing`, `title`, `artist`, `album`, `app`, `elapsed` (with its time),
  `duration`, `shuffle`, `repeat`, `controls` and `coverHash`. There is one copy, for the selected
  device. Section 4 uses the held `playing` and `title` for that device (leaving its `media_ms` alone),
  so the selection stays as it was unless another device beats it. `GET /api/media/now-playing` and
  the post to `hub_rf` (section 7) give it with `"held": true`, so a remote that slept through the
  last track and a `hub_rf` that starts again get the texts too.
- **The held session ends** with a report of `"idle"` or `available: false`, with the 90 s rule,
  when the activity ends or changes, and when another device is selected: yesterday's track does not
  come back with the next activity. A report with a `playing` that is not `null` replaces it.
- **When the device becomes watched** the held session stays until the first report whose `playing`
  is not `null`, for at most 5 s. A `null` in that time does not end it: the 30 s heartbeat may cross
  the notice. After the 5 s the entry counts as it is, `null` too.
- **An unbound media key in that time** waits for that first report, at most 3 s, and is then sent or
  dropped by section 3. The held `controls` are for display and do not decide it: they may be old. Only
  the last such key waits, a held volume key as one `tap`. It is kept aside and not on the thread of
  the key channel, which goes on with the next keys, and it is dropped when the activity changes or
  ends. For `POST /api/activity-key`, a key dropped by a newer key or by an activity change or end
  answers `200` with `kind` `none`, while a key left without a control after the report or after the
  3 s answers `unbound` (section 3).

### What a plugin declares and does

- `manifest.json` gets an optional array `capabilities`. `"media_source"` in it says that the
  plugin understands `media_watch` and marked controls (`control`, section 3); the Hub sends them
  to no other plugin. A Hub ignores values it does not know, and a Hub from before the field
  ignores it.
- The plugin sets `min_harmony_version` to the first release with the capability `now_playing`, or
  checks the capability at start and, without it, reports what it can without polling.
- **While not watched** a source that polls keeps its heartbeat of 30 s with `available` and
  `power`, and sends every field it no longer reads as `null`: `playing`, `title`, `artist`,
  `album`, `elapsed`, `duration`, `shuffle`, `repeat`, `cover`, `controls` (13.4 rule 2, never
  invent state). The Hub bridges the gap as above.
- **When it becomes watched** it polls at once and reports.
- A source that is told of changes (Sonos events, a local WebSocket) may ignore `media_watch` and
  report all the time.

## 6. Covers

The cover of a device is fetched only while the device is watched (section 5), so nobody's skipped
tracks cost a download.

1. **Address.** `http://` and `https://` only. The Hub resolves the host once, refuses an address
   that is the Hub itself (loopback or unspecified: the rule of `net_action.c`), and connects to the
   address it checked (`hub_fetch --connect-to`). It follows no redirect (`--no-redirect`). LAN
   addresses are allowed: Sonos, Music Assistant and Home Assistant serve their covers there. Only
   plugins and admin reporters can set `cover`, and an answer never says what was fetched.
2. **TLS.** A certificate is checked as for any download when the address is a public one. For a
   private address (RFC 1918, IPv6 unique local or link-local) it is not (`--insecure`), since a
   Home Assistant on the LAN often has a self-signed one. Whoever can stand between the two on the
   LAN could then read the cover's URL, so a reporter gives a URL that opens the picture and nothing
   else.
3. **Fetch.** At most 512 KB and 5 s, one at a time per device and two in all. The same URL is not
   fetched again. A failed one is tried again after 60 s while it is still the current one;
   `coverHash` stays `null` and the interfaces show the source's icon.
4. **Decode and resize** in a short-lived helper process, not in `hub_daemon`, whose memory would
   stay grown. It reads the size with `stbi_info_from_memory()` first and refuses more than
   1024x1024 pixels, and runs under a memory limit (`RLIMIT_AS`, 16 MB to start with). Measured with
   the tree's `stb_image.h` on a PC, the peak of a decode to RGB is 6.0 MB for a 1024x1024 baseline
   JPEG and 12.0 MB for a progressive one, both 4:4:4; at 1600x1600 it is 14.7 and 29.3 MB, too much
   for a 32 MB Hub. Reporters give a URL of 300 to 640 pixels where the source offers sizes. JPEG
   has to be compiled in for this helper: `icon_pack.c` reads PNG only. **One helper runs at a time
   on the Hub**, at low priority (`nice`) and with a time limit (`RLIMIT_CPU`, 10 s to start with):
   two progressive 1024x1024 pictures at once would need 24 MB. The others wait, and one whose
   `cover` is no longer the current one is dropped.
5. **Encode** as a palette PNG of at most 120x120 pixels, center-cropped, with 64 colours and, while
   it is above **8192 bytes**, with 32 and then 16. Remotes decode PNG only. Measured with Pillow on
   42 album covers of 600x600: as RGB PNG 38 of 42 are above the 16384 bytes of `RF_ICON_MAX_BYTES`;
   with 64 colours the median is 7.5 KB and 14 are above 8192 bytes; with 32 colours 2 are; with 16
   none is (largest 6.6 KB). A cover that still does not fit is dropped.
6. **Cache**, in RAM only: `/tmp/media_covers/<coverHash>.png`. A cover that a current
   `device_state` entry or the held session (section 5) names is never removed. Of the others the
   last 4 are kept on a 32 MB Hub and the last 8 on a 64 MB one.
7. **`GET /api/media/cover/<hash>`**: `image/png`, `Cache-Control: private, max-age=86400` (the
   route needs a login, so no shared cache may keep it), `404` for a hash the Hub does not have.

### To the remotes

Over `RF_MSG_ICON_START`, `RF_MSG_ICON_CHUNK` and `RF_MSG_ICON_END` with the icon type **`3`** and
the 16 characters of `coverHash` as the id, only to remotes with `RF_CAP_NOW_PLAYING`.

- **Streamed, not stop-and-wait.** Today's icon push runs in `RF_PM_ACTIVE`, where the remote gets
  about 7 Hub frames a second: 8192 bytes are 373 chunks, about 50 s. For type `3` the remote
  answers `RF_MSG_ICON_START` with `payload[4]` = `0xF2` (`RF_PUSH_STREAMED`), both radios switch to
  `RF_PM_TRANSFER`, and the chunks and `RF_MSG_ICON_END` follow with `RF_FLAG_STREAM`, by the rules
  of the streamed config push (`docs/HARMONY_RF_PROTOCOL.md`, `RF_MSG_CONFIG_END`): 2 ms apart, at
  most 15 in flight, sent again from the remote's count, both radios back to `RF_PM_ACTIVE` at the
  end. The goal is 8 KB in at most 5 s; it is not measured (section 11).
- **Only to a slot whose screen is on** (section 5), after the text of the same track, one transfer
  at a time on the Hub.
- **It gives way.** It never starts during a config push, an RF OTA or a blob transfer (a remote
  plugin, an IR config) to any slot, and does not wait for the icon lock. It is dropped when one of
  those or a custom icon needs the radio, when a key
  frame arrives (it starts again after 2 s without one), and when the track has another cover.
- **On the remote** type `3` is looked up and stored in `/tmp/media_covers/<id>.png` only, never
  under `/data`: a cover per track would wear the flash. The answer `0x04` ("already has it") checks
  that folder for this type. It keeps the last 8 covers (at most 64 KB). After a reboot the Hub sends
  the current one again.

## 7. RF protocol (`docs/HARMONY_RF_PROTOCOL.md`)

### Capability

`VERSION_REPORT` `payload[7]` bit **`0x08`**, `RF_CAP_NOW_PLAYING` (`0x080000`), reserved for it on
`main`. Older remotes send the bit as 0 and get none of the frames below.

### Types

| Type | Name | Direction |
|:---:|---|---|
| **`0x3F`** | `RF_MSG_NOW_PLAYING` | Hub -> Remote (ACK'd) |
| **`0x48`** | `RF_MSG_MEDIA_CONTROL` | Remote -> Hub (ACK'd) |

A type of its own for the controls matches the rest of the protocol (`RF_MSG_HA_VALUE` beside
`RF_MSG_HA_STATE`). On `main` everything up to `0x47` and `0x4A` to `0x4C` is used or reserved. An
open pull request takes `0x49` with the capability `payload[9]` bit `0x04` (`#1089`, a receiver's
volume), so `0x48` is the free number. Both types are added to `rf_is_valid_frame()`.

### `RF_MSG_NOW_PLAYING` (`0x3F`)

25 bytes; `payload[0]` is the part, unused bytes are 0:

| Part | Layout |
|:---:|---|
| `0x00` title, `0x01` rest of the title, `0x02` artist, `0x03` rest of the artist, `0x04` app | `[0]` part, `[1]` gen, `[2]` length, `[3..24]` text (22 bytes) |
| `0x05` META | `[0]` part, `[1]` gen, `[2]` state and repeat, `[3..6]` device, `[7]` flags, `[8]` volume, `[9..10]` controls, `[11..13]` elapsed, `[14..16]` duration, `[17..24]` cover hash |
| `0x06` TIME | `[0]` part, `[1]` gen, `[2]` state and repeat, `[3]` flags, `[4]` volume, `[5..7]` elapsed, `[8..10]` duration |

- `gen`: raised by one (wrapping) when the title, the artist, the app or the device changes. A new
  cover, new `controls` or another state keep it.
- `state and repeat`: bits 0 to 3 the state (`0` no session, `1` playing, `2` paused), bits 4 to 7
  the repeat mode (`0` not known, `1` off, `2` one, `3` all).
- `device`: the shortened device id (4 bytes, NUL-padded), as in `RF_MSG_HA_STATE`. **No device
  index is sent**, so a remote whose config push is still pending cannot take one device for
  another. The remote looks the id up in its own list for the device's icon. A device that is not in
  the list (past the 32 devices, a Home Assistant device on a remote without `RF_CAP_HA_DEVICES`,
  a `mediaDevice` it was not sent yet) gets the general media icon, and its controls still work.
- `flags`: `0x01` elapsed is known, `0x02` duration is known, `0x04` volume is known, `0x08` muted,
  `0x10` shuffle is known, `0x20` shuffle is on, `0x40` has a cover, `0x80` reserved (0). In TIME
  `0x40` is 0 and not read: the cover comes with META only.
- `volume`: 0 to 100. The volume bits are set only when the remote's volume keys reach this device,
  unbound or bound to it. With an AVR on the keys the speaker's level would be the wrong one.
- `controls`: 16 bits, little-endian, bit `n` as in section 3; `0` when `controls` is `null`.
- `elapsed`, `duration`: seconds, 24 bits, little-endian; larger values are sent as `0xFFFFFF`.
- `cover hash`: the 8 bytes in the order of the 16 hex characters: the first byte is the first two.

Text is UTF-8, cut only between characters: at most 44 bytes for title and artist and 22 for the
app.

### Delivery

- **Every part is ACK'd**: up to 3 tries, 300 ms each, one frame in flight per slot.
- **One pending state per slot, no queue.** The Hub builds each frame from the latest state when it
  sends it, also when it sends again (with a new sequence number when the content changed). When
  the track changes on the way, it starts again with the new `gen`.
- **Order**: the text parts that are not empty, then META. META goes out only when every text part
  of its `gen` was ACKed. For the remote a part it did not get is therefore empty, never lost.
- **On the remote**: text goes to a staging buffer, cleared by the first part with another `gen`.
  A META with the `gen` of the staging buffer shows the new text and its own fields together. A META
  with the `gen` already shown keeps the text and changes the rest: that is how new `controls` or a
  new cover travel. A TIME with another `gen` than the one shown is ACK'd and ignored.
- **No session** is a META with state `0`. The remote clears its card, the shown text, the staging
  buffer and both `gen` values, so the next part of any `gen` starts from nothing.
- **After a start of `hub_rf`** the first `0x3F` to a slot is a META with state `0`, before any text.
  `gen` starts again there while the remote kept running, and could otherwise match the one it
  shows: it would then keep the old title for the new track.
- **When**: a META when anything it carries changes, except that a change of state, position,
  volume, mute, shuffle or repeat alone goes as a TIME. A smooth `elapsed` sends nothing; a TIME to
  correct the clock goes out at most every 15 s while playing. At most one update a second per slot.
- **Only to a remote that is there.** The Hub keeps per slot the state the remote last ACKed. A
  slot that does not answer stays pending, and gets what differs when it is next heard: with its
  quick `RF_MSG_SYNC_REQUEST` on every wake, so a remote that slept through a track change gets the
  new track and not only a TIME.
- **After `RF_MSG_VERSION_REPORT`** the Hub no longer knows what the slot shows: `remote_ui` may have
  started and have nothing, but it also sends the report once a day and before each full sync
  request, and then still shows its session. So everything is sent again, "no session" too. With
  the Hub's config version that is at once; with another one a push follows, and the state goes out at
  its end.
- No frame to a slot without the capability, or while a push, a blob transfer or an RF OTA to it
  runs.
- **When the activity changes** the remote keeps its session until the Hub's next META. If both
  activities select the same device, nothing differs, nothing is sent, and the card is still right;
  otherwise the new session or state `0` follows.
- **When the activity ends** the remote clears the session itself, on `"-1"` in
  `RF_MSG_ACTIVITY_SYNC` with `payload[24]` `0x00` or `0x01` only. With `0x02` or `0x03` `"-1"` is the
  target of a power off that has started; it can fail and end on the old activity. The Hub
  forgets what the slots ACKed once, when the running activity becomes `"-1"`, so the next activity
  gets everything. It does not do so for each `"-1"` it sends: that is also the answer to every quick
  sync request without an activity, and it would send a META with state `0` every 800 ms.

A track change is at most 6 frames, about 1 s at the 7 frames a second of `RF_PM_ACTIVE`.

### `RF_MSG_MEDIA_CONTROL` (`0x48`)

- `payload[0..3]`: the device, as the META named it
- `payload[4]`: the control, 0 to 12 (section 3)
- `payload[5]`: `0` tap, or `RF_CMD_FLAG_PRESS` (`0x04`), `RF_CMD_FLAG_HOLD` (`0x08`),
  `RF_CMD_FLAG_RELEASE` (`0x10`) for a held `VolumeUp` or `VolumeDown`
- `payload[6..9]`: `value`, 32 bits signed, little-endian; `-1` toggle; `0` for a control without one
- `payload[10]`: an event counter, 1 to 255 and then 1 again, never 0. Every resend of one event
  carries the same number

**Tries**: 3, 300 ms each. When only the ACK was lost, the Hub gets an event twice, and a second
`Next` or toggle would undo or double it. So the Hub keeps the last number and its status per slot:
a repeated number is ACK'd with the same status and not run again. While the first is still being
checked, the repeat is not answered; the ACK follows with the result. A `RF_MSG_VERSION_REPORT` is only
a hint that `remote_ui` started and counts from 1 again, since it is also sent once a day and before
each full sync request. As for the key counter, the next event with the number `1` is then taken as a
new one, and any other repeated number is still a repeat.

**One in flight**: the remote sends the next `0x48` only once the one before was answered or given up
(3 tries). The Hub remembers one number, so a resend must never come after a newer event:
`Next` (5), `Next` (6) and then 5 again would skip three tracks. `RF_MSG_HA_VALUE` allows several
values in flight and is no model here. Keys work this way already (`rf_send_button_event()`).

**The device**: 4 bytes cannot name every device, since an id may be longer. `hub_rf` keeps the full
id of the last META it sent to the slot and compares the 4 bytes with that one's. Another device is
answered `0x01`: the card has changed since.

**The route**: `hub_rf` sends `POST /api/media/control` with the full id, `"live": true` and the slot
(section 3), on its worker and not on the receive thread, and ACKs with what the answer says.

ACK status (`payload[1]` of the ACK): `0x00` sent on (the Hub does not wait for the device), `0x01`
no such device, `0x02` not advertised, no such command, or a value it does not take, `0x03` the
plugin or the bridge is not there. For any status but `0x00`, and after the last try without an ACK,
the remote shows for a moment that it did not work and goes back to the state it was sent.

### How `hub_rf` gets the state

The state and the selection live in `hub_daemon`, and `hub_rf` reads no bus events. As for the Home
Assistant states (`POST /api/rf/ha-state`):

- `hub_daemon` posts the whole answer of `GET /api/media/now-playing`, a held session included, to
  the loopback route **`POST /api/rf/now-playing`** (`404` through the `/api/rf/*` proxy) when it
  changes, at most once a second, and once when `hub_daemon` starts. `position` is the one at the
  moment of posting. `hub_rf` counts on from it with its own monotonic clock and does not read
  `elapsedAt`, which is `null` while the Hub's clock is not set and jumps when it is.
- `hub_rf` reads `GET /api/media/now-playing` when it starts, again every 5 s until it succeeds, and
  sends no `0x3F` before.
- For a cover it reads the file named by `coverHash` in `/tmp/media_covers`.

### Volume in more than one frame

The card and the Now Playing screen take volume and mute only from `0x3F`. A Home Assistant device
page keeps `RF_MSG_HA_STATE`; both come from the same `device_state` entry, so they agree to within
one update. `RF_MSG_UI_STATE` (`#1029`) draws the state of single commands on their buttons and
never carries a device's `volume` or `muted`, so it does not meet either.

### Text on the remote

The Hub sends the text as reported. Before it draws, `remote_rf_sync.c` folds what the font does
not have: Latin Extended-A to its base letter (`ł` to `l`, `ś` to `s`) and typographic quotes and
dashes to ASCII (`#787`). For a line with characters that are still missing (Cyrillic, CJK) boxes
say nothing: a title is replaced by the app's name, or the device's when there is none, and an
artist line is left out. A larger font is a separate topic.

## 8. Remote screens

1. **The activity screen** shows the session without a tap:
   - **Hero** when the activity has no screen buttons, or in the Carousel home layout: the card,
     with the device rows below it and the playing device marked.
   - **Docked Bar** (46 px above the gesture handle) when it has screen buttons.
   - Both show the state, title, artist or app, and progress when `elapsed` or `duration` is known
     (no "Live" badge guessed from a missing one). A title equal to the app is not shown twice. A
     small mark shows mute.
   - The clock is redrawn once a second only while the screen is on, the state is playing and the
     card, bar or screen is visible.
   - A tap opens the Now Playing screen, and so does a key or button bound to `now_playing`
     (section 3).
2. **The Now Playing screen**:
   - the cover (up to 120 px), or the device's icon;
   - title, artist, app, and a progress bar. Dragging it sends one `SeekTo` when the finger lifts,
     only when `SeekTo` is advertised;
   - `Previous`, `PlayPause` (or `Play` and `Pause`), `Next`, `Shuffle` and `Repeat`, each only when
     advertised, sent with `RF_MSG_MEDIA_CONTROL`;
   - a volume strip that sends the hard keys `VolumeUp`, `VolumeDown` and `VolumeMute`
     (`RF_MSG_BUTTON_PRESS`). The Hub then applies the activity's bindings, so the AVR gets them
     where it should, and else the media device (section 3);
   - an optional setting, off by default, to open the screen when the session starts to play.
   - Hard keys act as on the activity screen (section 3); the touch controls always go to the device
     shown.
3. **No device switcher in the first version.** The remote does not know the other sessions and no
   frame carries them. `mediaDevice` is the way to choose; bit `0x80` of `flags` is left free for a
   later design.
4. **Host rendering**: `tools/remote_render` gets `--np-*` options for each field above, for the
   pictures in the pull requests.

## 9. Web UI, Home Assistant and plugins

- **Web UI (`app/ui`)**: the choice of the media device in the activity editor (Automatic, a device,
  Off) with the offer to clear bound playback keys (section 4), and a Now Playing card on `GET /api/media/now-playing`, the `device_state` event, the cover route and
  `POST /api/media/control`. While its page is visible it sends `media_watch`.
- **Home Assistant (`ha-harmony-ng`)**: `control` in the catalog, `SeekTo`, `Shuffle` and `Repeat`
  as new commands, and in the reports `title`, `artist`, `album`, `elapsed`, `duration`, `shuffle`,
  `repeat`, `controls` (from `supported_features`) and `cover`: `entity_picture` with the server's
  address in front, one the Hub can reach. Home Assistant already keeps those states current, so the
  integration reports the media fields all the time and the bridge gets no `media_watch` (section 5).
- **Plugins (`harmony-ng-plugins`)**: `"capabilities": ["media_source"]`. First `sonos-upnp`
  (`#66`), then `apple-tv`, `music-assistant`, `spotify` and a demo source for tests.

## 10. Phasing

**The feature reaches users whole.** PR 1 and PR 2 are merged with it switched off at build time
(the tests switch it on): no `now_playing` capability, the new fields ignored, no `media_watch`, no
RF frame, no choice in the editor. PR 3 switches it on. A release cut in between ships nothing of
it.

| Phase | Scope |
|---|---|
| **PR 0** | This document |
| **PR 1** | Hub core: the fields of section 2, controls and routing, hard keys, `GET /api/media/now-playing`, `mediaDevice` **with its choice and the offer for bound keys in the `app/ui` activity editor**, `media_watch`, the manifest's `capabilities`. The documents below |
| **PR 2** | Covers on the Hub: helper, cache, `GET /api/media/cover/<hash>` |
| **PR 3** | RF: `0x3F`, `0x48`, type `3` covers, the capability bit, the card, the Now Playing screen, the `now_playing` key; `#946` rebased onto PR 1 and PR 2. Switches the feature on |
| **PR 4** | The `app/ui` card; `ha-harmony-ng` (section 9); `sonos-upnp` (`harmony-ng-plugins#66`), which must report `controls`, `shuffle`, `repeat` and `cover`, take marked controls (it has `MuteToggle`, `ShuffleToggle` and `RepeatToggle` today, and no `SeekTo`), answer `media_watch` or say that it is told of changes, declare `media_source` and set `min_harmony_version` |

`#946` and `harmony-ng-plugins#66` stay open until this document is merged and then follow it.

Documents that change with PR 1:

- `docs/API.md` 1.2 and 10.14 (the capability), 3.3 (`mediaDevice` as a reference), activity-save,
  `POST /api/activity-key` and `GET /api/activity-keys` with `detail` (`media_control`), 7.6
  (`now_playing`);
- 5.1 (`live` on `POST /api/media/control`), 8.1 (the MQTT action `media_control`), section 10 (the
  WebSocket actions `media_control` and `media_watch`), 14 (`control` in `device_command`);
- 11.5: `/api/media/now-playing` and `/api/media/cover/...` in the `user` role's `GET` row,
  `/api/media/control` in the `POST` row, `media_control` and `media_watch` in the WebSocket list;
- 12.2 (`control`) and 12.4;
- 13.4: the new fields and `covers_dropped`; rule 8 ("Display fields do not drive anything") no
  longer holds, since `playing` and `controls` choose the media device and route its keys, though
  still not the activity engine; the size budget: an entry with all 13
  controls, a 512-byte `cover` and 30-byte texts takes about 1000 bytes. 8 fit a plugin's datagram of
  8192 bytes, 6 with texts at their limit, 14 with a 100-byte `cover` (measured in the review);
- 13.5: "always all eleven" display fields becomes fifteen (`shuffle`, `repeat`, `coverHash`,
  `controls`);
- `docs/PLUGINS.md`, `docs/openapi.yaml`, `docs/ROADMAP.md` (the tasks). `docs/PLUGINS.md` gets the
  rule for a report that is too long: a report holds all devices of its reporter and cannot be split,
  so above 8192 bytes the plugin leaves out `cover` fields, the longest first, until it fits. The Hub
  drops a longer datagram whole, today without a word, and after 90 s every device of that plugin is
  `unknown`. It gets a log line, at most once a minute.

`docs/HARMONY_RF_PROTOCOL.md` changes with PR 3.

## 11. Decided, and still to measure

The open questions of version 0.1:

| Question | Decision |
|---|---|
| Controls in `0x3F` or a type of their own | Their own, `0x48` (section 7) |
| Covers on the remote in RAM or flash | RAM (section 6) |
| `mediaDevice` outside `deviceIds` | Allowed (section 4) |
| Now Playing off for one activity | `"mediaDevice": "none"` (section 4) |
| Transport keys the activity leaves unbound | They go to the selected media device; bound keys keep their binding, and a device page's keys stay with that device (section 3). Settled in the review of `#959` |
| One capability or several | One, `now_playing` (section 1) |
| Decoder on the Hub | `stb_image.h`, already in the tree, in a helper process. New: a small quantiser and a palette PNG encoder (section 6) |

To measure on hardware before PR 2 and PR 3 are merged:

1. The helper's peak memory on a 32 MB Hub with a 1024x1024 progressive JPEG, and whether 16 MB is
   the right limit; the time it takes there, for the 10 s of `RLIMIT_CPU`.
2. The time of an 8 KB cover in `RF_PM_TRANSFER` on an Elite and an Ultimate, and whether keys
   pressed meanwhile are slower.
3. A track change with two remotes awake, and five quick skips in a row.
4. How long a source that polls takes to report after a pickup, for the 5 s and 3 s of section 5, and
   the first `Pause` after a quiet time with a remote that has no screen.
5. How 64, 32 and 16 colours look on the remote's screen.
