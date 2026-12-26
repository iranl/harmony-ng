# Remote plugins: themes and apps for the screen remotes

Packages for the touchscreen remotes (Harmony Elite, Companion-less screen remotes): **themes**
(data only: colours, fonts, images) and **apps** (a program that runs on the remote beside
`remote_ui`). Only remotes on the Linux 6.18 system take them; the built-in themes keep working on
the stock kernel. Hub plugins are another thing (docs/PLUGINS.md): they run on the Hub. So are
the Hub's remote input plugins (`"kind": "remote"` in docs/PLUGINS.md: a decoder for a Bluetooth
remote, run by the Hub); a remote plugin here is a package that runs on a screen remote, and its
manifest says so with `"target": "remote"`, which the Hub's plugin manager refuses.

The remotes have no network of their own: everything reaches them over the Hub's radio, and an
app reaches the Hub only through the gateway below.

| Part | Where |
|---|---|
| Package checks (both sides) | `payload/source/remote_plugin_pkg.c` |
| Radio messages | `rf_proto.h`, docs/HARMONY_RF_PROTOCOL.md (`0x40`..`0x42`, `0x44`, `0x45`) |
| Hub: transfer, control | `payload/source/rf_plugin.c` (hub_rf) |
| Hub: API, record, catalog, gateway | `http_api_remote_plugins.c`, `remote_plugin_catalog.c`, `remote_plugin_gateway.c` (hub_daemon), docs/API.md 7.7 |
| Remote: install, list, themes | `payload/source/remote/remote_plugin.c` |
| Remote: app runtime | `payload/source/remote/remote_plugin_app.c` |
| Developer tool over USB | `tools/remote_plugin.py` |
| SDK for apps | `tools/remote_plugin_sdk/` |

## 1. Package

A `.tar.gz` of at most 4 MB (8 MB unpacked; 1 MB and 3 MB on remotes up to 4.1.0, and 1 MB for an upload through the web UI; 160 files, 4 folder levels):

```
manifest.json      required
icon.png           optional, shown in lists (at most 240x320 like every PNG)
preview.png        optional, the marketplace's picture
theme.json ...     a theme's files (section 2)
bin/ assets/ locale/   an app's files (section 3)
```

Every entry is a plain file or folder: no links, no absolute or `../` names, no hidden names. Both
the Hub (before it sends) and the remote (before it installs) check every file: PNGs by their
header (at most 240x320), `.faa` fonts by their tables, JSON files must parse (64 KB each).

### manifest.json
```json
{ "target": "remote", "type": "theme", "api": 1,
  "id": "neon", "name": "Neon", "version": "1.0.0",
  "theme_api": 1, "min_harmony_version": "4.1.0" }
```
```json
{ "target": "remote", "type": "app", "api": 1,
  "id": "snake", "name": "Snake", "version": "1.0.0",
  "platform": "v4-time64", "libc": "static", "entrypoint": "bin/snake",
  "draw": "canvas", "entries": ["apps"], "keys": ["dpad", "ok", "back"],
  "memory_kb": 2048, "permissions": [] }
```

| Field | Meaning |
|---|---|
| `target` | Always `"remote"`. The Hub's plugin manager refuses these packages and the remote refuses every other (Hub manifests use `"kind": "remote"` for Hub plugins that take presses from a remote: another thing) |
| `type` | `theme` or `app`. An unknown type is refused, so later types are safe to add |
| `api` | The manifest format, 1 |
| `id` | 1 to 16 of `a-z 0-9 -`, not starting or ending with `-`. A folder name on the remote |
| `name` | 1 to 40 characters of UTF-8 |
| `version` | `x.y.z`, each 0 to 255 |
| `min_harmony_version` | Optional: the oldest Hub firmware that may install it |
| `theme_api` | Theme only: the theme format it needs (1). A remote reports the one it draws |
| `platform`, `libc` | App only: `v4-time64`, and `static` (recommended) or the uClibc-ng version (`1.0.59`) of the remote's root file system |
| `entrypoint` | App only: the program, a file in `bin/` |
| `draw` | App only: `canvas` (frames) or `view` (a screen description, drawn by `remote_ui`) |
| `entries` | App only: where it shows: `apps` (the Apps screen), `settings` (Settings > Plugins), `device` (an action on a device's page), `activity` (a page of a running activity) |
| `keys` | App only: the keys it takes: `dpad`, `ok`, `back`, `digits`, `media`, `colours`, `channel`, `touch`. Every other key still goes to the Hub; Activities and Off always belong to `remote_ui` |
| `memory_kb` | App only: its address space limit (256 to 16384, default 4096) |
| `permissions` | App only: the gateway services it may call (section 8) |

## 2. Themes

A theme package is the folder a built-in theme has in `remote/themes/<name>/`, plus
`manifest.json`: `theme.json` (palette, layout, fonts, wallpaper), `.faa` fonts and PNGs. It is
installed into `/data/themes/<id>/`, so day/night switching, font sizes and the theme picker just
work. The folder's `manifest.json` is what marks it as a plugin theme: the remote never installs
over, or removes, a theme folder without one (a built-in one).

- **Reserved names.** `classic`, the firmware's own themes (`colourful`, `original`) and the
  shared folders (`icons`, `custom`) are refused as ids: a remote firmware update replaces those
  folders.
- **Dark and Light.** The firmware no longer ships `dark` and `light`, to keep the remote's
  update small: they are packages in the official repository. A remote keeps the copy an older
  update installed (that copy has no `manifest.json`); a package of the same id replaces it, and
  it can be removed like any plugin theme. Without them the default day and night themes are
  Colourful and Classic. A theme the Hub picks in the settings push (Dark or Light from the
  app) that the remote does not have is ignored: the remote keeps the theme it shows.
- **Bundled themes.** `aurora`, `dusk`, `tide`, `original-aurora`, `original-dusk` and
  `original-tide` come with the firmware and are also packages in the official repository. The
  firmware's copy has a `manifest.json` with `"bundled": true`, so the remote lists it as a plugin
  theme: a package of the same id (any version) replaces it, and it can be removed like any plugin
  theme. A firmware update (RF or `remote/deploy_remote.py`) replaces only a copy that is still
  bundled: it keeps a theme installed from a package, and does not bring back a removed one (the
  remote leaves `/data/themes/.<id>.removed`; installing it again, or a factory reset, clears it).
  A package never carries `bundled` (both sides refuse it). Firmware from before the bundled
  manifests shipped these folders without one; a package replaces those too.
- **`assets`.** A variant may take the fonts and icons of a built-in theme (`"assets": "original"`,
  `"assets": "colourful"`) or its own (not `dark` or `light`, which are plugins now); never those of another plugin theme, which could be removed
  under it (so not those of a bundled theme either).
- **`needs`.** `theme.json` may list features it needs (`"needs": ["rows.flat", "layout.grid"]`).
  A remote that lacks one refuses the theme at install (`RF_PLUGIN_ERR_NEEDS`) instead of drawing
  it wrong. Known features: `rows.flat`, `rows.glass`, `navigation.footer`, `footer.help`,
  `footer.opacity`, `layout.grid`, `layout.carousel`, `layout.list`, `grid.textured`,
  `grid.labels`, `grid.wide_icons`, `grid.active_overlay`, `keypad.telephone`, `fonts.large`,
  `fonts.display`, `fonts.progress`, `large_text`, `wallpaper`, `glass_controls`, `icon_light`,
  `line_art`, `assets` (`remote_theme_need_ok()` in `remote_plugin.c`). A new firmware feature
  that themes can use adds its name there.
- **Drawing stays in firmware, looks go to packages.** A theme option needs code in
  `remote_theme.c`; a new look is a package.
- **Selection by name.** `POST /api/remote-plugins/theme` (`RF_MSG_PLUGIN_CTRL` set theme) picks
  any theme by name, for now, the day or the night. The settings push keeps sending built-in
  themes by number for older remotes and leaves a remote's other choice alone.
- **Removal.** Removing the theme in use (also as the day or night theme) switches to Classic
  first.

## 3. Install and transfer

```
admin --POST /api/remote-plugins/install--> hub_daemon: check, stage in /tmp/rplugin_hub
      --loopback--> hub_rf: RF_MSG_BLOB_START, data frames, RF_MSG_BLOB_END
      --radio--> remote_ui: digest, unpack in /tmp, check again, copy to /data, swap
```

- The Hub checks free RAM in `/tmp` first (some Hubs have 32 MB) and deletes its copy after a
  successful transfer; a staged package of a failed one is removed after 15 minutes.
- The radio part uses the windowed frames of the remote update (docs/HARMONY_RF_PROTOCOL.md):
  about 6.5 KB/s, so a 180 KB theme takes about 30 s. A transfer that stops can be resumed: the
  remote keeps the received chunks of the same blob in RAM.
- The remote unpacks beside the installed version (`/data/themes/.<id>.new`), keeps 4 MB free on
  `/data` for a firmware update (`RPLUGIN_DATA_RESERVE`; phase 0 of the plan measures the real
  need), and swaps only when every file was written. An app's binary must pass `--check` before the
  swap.
- The Hub keeps what it installed per remote by unit id (`/data/harmony/remote_plugins.json`);
  `GET /api/remote-plugins?live=1` compares it with the remote's own list and gives the remote's
  free space (`space`). The Hub asks for that room before it sends a package and refuses one that
  will not fit; the remote checks again itself.
- Factory reset of the remote removes every plugin, the apps' data and the themes.

## 4. Marketplace

`GET /api/remote-plugins/catalog` reads the repositories, the official one first:
`https://raw.githubusercontent.com/Harmony-NG/harmony-ng-remote-plugins/main/repository.json`
The Hub keeps the catalog for 10 minutes in `/tmp`.

```json
{ "catalog": "remote-plugins",
  "plugins": [
    { "id": "neon", "type": "theme", "name": "Neon", "version": "1.0.0",
      "description": "Dark with neon accents", "author": "...",
      "url": "https://github.com/Harmony-NG/harmony-ng-remote-plugins/releases/download/neon-v1.0.0/neon.tar.gz",
      "sha256": "<64 hex>", "size": 182340, "preview": "https://.../neon.png",
      "theme_api": 1, "min_harmony_version": "4.1.0" },
    { "id": "snake", "type": "app", "name": "Snake", "version": "1.0.0", "url": "...", "sha256": "...",
      "api": 1, "platform": "v4-time64", "libc": "static", "permissions": [] }
  ] }
```

- The official `repository.json` is signed like the Hub plugin catalog: `repository.json.sig`
  beside it, the Ed25519 signature (128 hex characters). It verifies with a remote catalog key
  (`OTA_CATALOG_PUBKEYS` in `payload/source/ota_keys.h`, the secret `OTA_SIGNING_KEY` of
  harmony-ng-remote-plugins) or a firmware release key. A catalog key signs nothing else, so that
  repository's secret cannot sign a Hub update. A catalog whose signature does not match is
  refused; the last verified entries stay.
- `"catalog": "remote-plugins"` is required in every repository: the same key signs the Hub
  plugin catalog, and this field keeps one from passing for the other. The Hub plugin manager
  also refuses any package whose manifest has a `target` other than `hub`.
- An admin may add up to 7 more repositories (`POST /api/remote-plugins/repositories`, sign-in
  on): read unsigned, their entries are marked `"verified": false`, and an id the official
  catalog has always installs from the official catalog. The Hub keeps the official catalog's
  ids in `/data/harmony/remote_plugin_official_ids.json` (each verified read adds the new ones),
  so while the official catalog cannot be read an added repository still cannot install under
  an official id: that install is refused with 409, as is any unverified install before the
  official catalog was ever read.
- The package's manifest id must be the catalog entry's id: a package under another id is
  refused with 409, so an entry cannot carry an official app or theme under a name of its own.
- Every install from a catalog is checked against the entry's `sha256` before anything else.
- Entries need `id`, `type`, `version`, an `https://` `url` and `sha256`; others are dropped.

The web app shows the catalog under Settings > Remotes > a remote > Themes and apps, with the
themes and apps the Hub installed on that remote, and installs from a file.

## 5. App runtime

`remote_ui` runs one app at a time (`payload/source/remote/remote_plugin_app.c`), opened from
the status bar menu > Apps, from Settings > Apps, or by the Hub (`POST /api/remote-plugins/launch`).
Settings shows the Apps row (a seventh category, below Updates) while an app is installed, so a
remote driven by its hard keys only (touch and the capacitive keys off, where the menu cannot be
opened) reaches it with the keys that drive the screen: next tab to Settings, down to Apps,
select to open. The picker takes the rocker and the D-pad to choose, Light On and OK to start,
and Back, Light Off and Plug On to go back (the keys these roles fall back to with touch off).

- **Process.** Its own session and process group, its own uid, no supplementary groups, nice 10,
  and `oom_score_adj` 1000 (the kernel's first choice when memory runs out). The uid is the first
  free one from 20000, kept for the id in `/data/plugin-data/.uids` (root's, mode 0600), so two apps
  never share one. A uid still owning a folder in `/data/plugin-data` is never given out, and a
  damaged line of the table is skipped (logged; the next write drops it). Removing the app kills
  every process of the uid, deletes its folders, its log and what the uid owns in `/tmp` (its
  `HOME`), and frees the uid only once its data folder is gone; until then the removal answers an
  error and can be repeated, also when only the data folder is left. At its stop, every process of that uid is killed,
  also one that left the group with `setsid()`, and the next start waits until none is left. Limits: `RLIMIT_AS` = `memory_kb`, files of at most 4 MB, 16
  processes, 32 descriptors, no core files. The working directory is its data folder
  `/data/plugin-data/<id>` (its own, mode 0700); the package folder is read-only to it. stdout
  and stderr go to `/tmp/rplugin-<id>.log`. The radio, input and display stay closed to it: the
  kernel has no namespaces or seccomp, so the uid and the limits are the isolation (docs: the
  official catalog is reviewed and signed; other repositories show a warning).
- **Room.** The free space on `/data` and `/tmp` is checked every 2 s while the app runs: below
  half the room an install keeps free, the app is stopped and reported as crashed, and the log
  says which filesystem filled.
- **Install check.** The entrypoint must be a 32-bit ARM ELF program, and `bin/<entry> --check`
  must exit 0 within 3 s, run as the app's uid; else the install is refused and the old version
  stays.
- **Protocol.** fd 3 is a `SOCK_SEQPACKET` socket, one message a packet, its first byte the type
  (`payload/source/remote/remote_app_proto.h`); fd 4 is the canvas (draw `canvas`): two 240x320
  RGB565 images, shared. The app draws in one, sends `FRAME` with its number, and draws in the
  other until `FRAME_DONE` gives the first back.
- **Keys.** The app gets the keys its manifest lists (`KEY` with the Linux code and the Harmony
  code, press, repeat, release). Every other key goes to the Hub as always (volume works during a
  game), also one that is a navigation key of the activity (it does not step the page behind).
  Back, or the activity's Back navigation key, leaves an app that does not take it; the
  Activities and Devices keys always leave.
  A key held when the app starts is not sent to it; the press that leaves it is not sent on.
  Touch: an app that lists `touch` gets the lifts; in front, no tap reaches the screen under it.
- **Screen off.** `PAUSE`, then `SIGSTOP`; on wake `SIGCONT` and `RESUME` (draw a frame). An app
  paused for 10 minutes is stopped.
- **Heartbeat.** An app silent for 5 s (not paused) is killed and reported as crashed; the SDK
  sends `PING` every second while it waits for events.
- **Stop.** `STOP`, then `SIGTERM` to its group, `SIGKILL` 2 s later. The remote reports each
  start and end to the Hub (`RF_MSG_PLUGIN_CTRL` `0x84`), which shows it in
  `GET /api/remote-plugins?live=1` (`app`).
- **Gateway messages.** `HUB` messages go to the Hub in `RF_MSG_PLUGIN_DATA` fragments, sent by a
  thread that holds back while a key is down; `remote_ui` puts the app's id in front, so an app
  cannot pose as another one. The services behind them are in section 8.
- **Trigger files.** `remote_ui` obeys `/tmp/trigger_*` only when it made them, as root (apps
  can write `/tmp`); its own work files are in `/tmp/.rplugin`, root's folder, mode 0700, made at
  start before any app runs, and refused when another uid owns it or others may read it.

## 6. Writing an app

`tools/remote_plugin_sdk/` holds the SDK: `hng_app.h` (one header: open, events, canvas,
present, gateway calls, heartbeat), `hng_emu.c` (runs an app on a PC: keys from stdin, frames to
`frame.ppm`) and `examples/snake` (the first app: D-pad, OK, Back, best score in its data folder).

```sh
cd tools/remote_plugin_sdk/examples/snake
./build.sh host && cc -O2 -I../../../../payload/source/remote ../../hng_emu.c -o ../../hng_emu
../../hng_emu ./build/snake-host        # type up, down, left, right, ok, back, quit
./build.sh                              # bin/snake for the remote, snake-1.0.0.tar.gz
```

Build static with the remote's ARM toolchain (`build/compile_all.sh` names it): a static program
does not depend on the remote's C library. A shared one must say `"libc": "1.0.59"` (the
uClibc-ng the remote reports, `GET /api/rf/status` `libc`), and the Hub refuses it for a remote
with another one.

## 7. Developing over USB

`tools/remote_plugin.py` installs, runs, stops, removes and lists plugins on a remote at
192.168.2.1 over SSH, without the Hub, and shows an app's log:

```sh
python tools/remote_plugin.py install tools/remote_plugin_sdk/examples/snake/snake-1.0.0.tar.gz
python tools/remote_plugin.py run snake
python tools/remote_plugin.py logs snake -f
```

It writes root's trigger files (`/tmp/trigger_plugin_install|run|stop|remove`, one line: the
package in `/tmp/.rplugin` or the id); `remote_ui` answers in `/tmp/.rplugin/result`. The Hub
does not know a package installed this way, and its app gets no gateway access until an admin
installs it through the Hub and accepts its permissions.

`put` copies a data file into an installed app's own folder (`/data/plugin-data/<id>`), for what
is too large for a package (4 MB) or may not be published with it, such as a game's data file:

```sh
python tools/remote_plugin.py put doom DOOM.WAD     # 11 MB: about 20 s over USB
```

The name is 1 to 64 characters of letters, digits, `.`, `_` and `-`, not starting with a dot. It
refuses an app that is not installed (exit 3) and a file that would leave less than 4 MB free on
`/data` (exit 4); it writes to a hidden part file, checks the size, then renames it (exit 5 when
the copy was cut). Over the radio there is no such transfer: a file that large would take
minutes and is refused.

## 8. Gateway

An app reaches the Hub only through the gateway (`payload/source/remote_plugin_gateway.c`):

```
app --socket--> remote_ui --RF_MSG_PLUGIN_DATA--> hub_rf --loopback--> hub_daemon gateway --> service
```

A request `{"id":7,"call":"activity.start","args":{"activity":"12"}}` gets
`{"id":7,"ok":true,"result":{...}}` or `{"id":7,"ok":false,"code":403,"error":"..."}`. An event
is `{"event":"activity_state","data":{...}}`. Each message is JSON of at most 4 KB; a larger
answer is replaced by code 413. In the SDK: `hng_hub_call(&app, "activity.start",
"{\"activity\":\"12\"}")` returns the id, and the answer comes as an `HNG_EV_HUB` event.

**Checks.** `remote_ui` puts the running app's id in front of each message. The Hub checks every
call against its own record of that app on that remote (`/data/harmony/remote_plugins.json`):
installed through the Hub, permissions accepted by an admin, and the call's permission among
them. What the remote says about itself does not count. An app the Hub does not know (installed
over USB) gets `hub.info` and `hub.services` only. Each app gets 10 calls at once, then one call
every 250 ms (code 429). Every service is a row of one table; nothing passes REST calls through,
so an app cannot reach users, tokens, network settings or updates.

| Service | Permission | Args | Result |
|---|---|---|---|
| `hub.info` | none | | `version`, `gateway`, `slot`, `known`, `accepted` |
| `hub.services` | none | | `services`: `name`, `version`, `allowed` for this app |
| `activity.list` | `activity.read` | | `activities`: `id`, `name` |
| `activity.state` | `activity.read` | | as the WebSocket `get_state` |
| `activity.start` | `activity` | `activity` | `state` |
| `activity.stop` | `activity` | | |
| `devices.list` | `devices.read` | `device` (optional) | `devices`: `id`, `name`; with `device`, that one with `commands` |
| `devices.state` | `devices.read` | `deviceId` | as `device_state` |
| `devices.command` | `devices` | `deviceId`, `command`, `cmdAction`, `repeat`, `hold`, `value` | as `send_command`, on the device's own transport |
| `ir.raw` | `ir.raw` | `timings`, `frequency`, `port`, `repeats` | `count`, `duration_ms` |
| `bt.status` | `bt` | | `pairing`, `profile`, `pin`, `hosts`, `connected`, `powered` |
| `bt.key`, `bt.text`, `bt.mouse` | `bt` | as the WebSocket actions | |
| `bt.pair.status` | `bt.pair` | | as `bt.status` |
| `bt.pair.start` | `bt.pair` | `deviceId`, `name`, `profile`, `pages` | as `POST /api/bt-pairing` |
| `bt.pair.stop` | `bt.pair` | | |
| `bt.pair.pin` | `bt.pair` | `pin` or `cancel` | as `POST /api/bt-pairing-pin` |
| `rf.wake`, `rf.sleep` | `rf.sleep` | | the app's own remote only |
| `mqtt.publish` | `mqtt` | `topic`, `payload` | see below |
| `events.subscribe` | `events` | `events`: names | `expires_in` |
| `storage.get` | `storage` | `key` (optional) | `value`, or all `values` |
| `storage.set`, `storage.delete` | `storage` | `key`, `value` | |

- Only the listed args reach the Hub's command code; anything else is left out.
- Sensitive permissions, marked at install: `bt.pair`, `ir.raw`, `mqtt.any`, `rf.sleep`.
- **MQTT.** An app may always publish under `<base>/remote_plugins/<id>/`. With `mqtt.any` it may
  also publish on any topic outside the Hub's own `<base>/` tree that the Hub does not subscribe
  to itself: `harmony/ir/pronto`, `<discovery>/status` and every other topic of
  `hub_mqtt_topics.c` are refused for every app. No wildcards.
- **Events.** `activity_state`, `activity_progress`, `bt_status`, `rf_status`, `sleep_timer`,
  `ha_bridge`, `device_state`. An event that carries what a read permission covers needs it too:
  `activity_state` and `activity_progress` need `activity.read`, `bt_status` needs `bt`,
  `device_state` needs `devices.read` (403 otherwise). A new list replaces the old one; an empty
  list ends it. A
  subscription lasts 10 minutes unless renewed, and ends when the app ends or its remote stops
  taking messages. Only the latest event of each type waits to be sent, and answers go first.
- **Storage.** One JSON object for each app on each remote, at most 16 KB, in
  `/data/harmony/remote_plugin_storage/<remote>_<id>.json`. Removing the app from that remote
  (`POST /api/remote-plugins/remove`) deletes it; an update keeps it.
- Not yet: `ha.*`, `plugin.send`/`plugin.on` (messages to Hub plugins) and `plugin.pair.*`. Each
  is one more row (section 10).

## 9. Views

An app with `"draw": "view"` sends no pixels. It describes a screen (`hng_view()`), and
`remote_ui` draws it in the active theme, font size and text direction. `remote_ui` also moves
the focus with the arrows and types PIN digits itself:

```json
{"title": "@title",
 "items": [
   {"type": "text", "text": "@hint"},
   {"type": "item", "id": "tv", "label": "Living room TV", "detail": "connected"},
   {"type": "button", "id": "start", "label": "@start"},
   {"type": "progress", "value": 40},
   {"type": "pin", "id": "pin", "digits": 6}],
 "focus": "start"}
```

- At most 16 items. `progress` -1 means busy. A list longer than the screen scrolls with the
  focus.
- A text that starts with `@` comes from the package's `locale/<lang>.json`, with
  `locale/en.json` as fallback, so a view needs no translation code.
- The app gets `HNG_EV_VIEW` events: `{"event":"select","id":...}` for OK or a tap,
  `{"event":"pin","id":...,"value":"123456"}` when the digits are in, and `{"event":"back"}`
  for the back arrow, when the app takes Back (`"keys": ["back"]`). An app that does not take
  Back is left by it.
- A new view keeps the focus on the item with the same id, unless `focus` names another.

`tools/remote_plugin_sdk/examples/bt-pair` pairs the Hub as a Bluetooth keyboard from the remote
this way: device list, start, PIN, paired, cancel, a 2-minute timeout, and the messages for a
missing service (404) or permissions that were not accepted (403). In `hng_emu` the Hub's answers
are typed as `hub {...}` lines.

## 10. Adding a gateway service

1. Write `svc_<name>()` in `remote_plugin_gateway.c` on code the Hub already has. Use
   `run_action()` for a `hub_cmd_execute` action, and list the args it may pass on. Use a
   function the REST route also calls, as `bt_pairing_request()`. Never call the REST API.
2. Add one row to `SERVICES`: name, version, permission. A name never changes meaning; a later
   version only adds to it, and apps look at `hub.services`.
3. A permission that can pair, send raw signals or reach other systems goes into
   `sensitive_permission()` in `http_api_remote_plugins.c`.
4. Add a case to `tests/test_remote_plugin_gateway.c` with and without the permission, and a row
   to the table in section 8.

## 11. Adding a remote plugin (Wave 2)

A feature for the remotes that needs no change to `remote_ui` is a remote plugin in
`Harmony-NG/harmony-ng-remote-plugins`, not a pull request here. Examples are pairing wizards,
device layouts and games.

- Start from `tools/remote_plugin_sdk/examples` (it seeds that repository's `sdk/` and
  `template/`). Use a view when the screen is lists, buttons and PINs; use a canvas for
  graphics.
- Ask only for the permissions you call. Check `hub.services` at start, and hide what this Hub
  lacks.
- A service the Hub lacks is a pull request here (section 10) with its test, before the plugin.
- Test on a PC with `hng_emu`, then on a remote with `tools/remote_plugin.py`.

That repository holds the published apps (`snake`, `bt-pair`, `doom`), the bundled themes, a copy
of the SDK in `sdk/` (with its own test, `sdk/tests/test_hng_app.c`) and the workflow that builds
the apps with the remote's toolchain, packs each plugin, releases it and signs
`repository.json`. Keep `sdk/hng_app.h` and `sdk/remote_app_proto.h` the same as here.

### Tests

| What | Test |
| --- | --- |
| Packages: manifest, tree, versions, bundled names, `assets`, locale size, frame types | `tests/test_remote_plugin_pkg.c` |
| The remote: install, update, remove, bundled themes, room, list frames, the RF update's theme step, unsafe archives (links, `../`, absolute names), file modes, the work folder's and a request's owner | `tests/test_remote_plugin.c` |
| The app runtime with a real app: start, fds, keys by class, touch, pause, stop, crash, a `setsid()` child, the uid table, a full filesystem | `tests/test_remote_plugin_app.c` |
| hub_rf: control requests, the plugin list and the remote's room, app state | `tests/test_rf_plugin.c` |
| The catalog: signature (catalog or release key; a development key refused), entries, added repositories, official ids, download | `tests/test_remote_plugin_catalog.c` |
| The Hub routes against a fake hub_rf: install checks, unsafe archives, 507, records, controls, catalog installs (id mismatch, official ids) | `tests/test_remote_plugins_api.py` |
| The gateway: permissions, MQTT topics (the Hub's own subscriptions refused), events, storage | `tests/test_remote_plugin_gateway.c` |
| The Hub plugin manager refuses a `"target": "remote"` package | `tests/test_plugin_mgr.c` |
| `tools/remote_plugin.py` pack and put, the deploy's theme command | `tests/test_remote_plugin_tools.py` |
| The /app screen | `app/ui/src/features/settings/remotes/RemotePluginsScreen.svelte.test.ts` |


## 12. Now playing and activity pages

- **Now playing.** Now playing is core, specified in docs/NOW_PLAYING_DESIGN.md (PR #959; the
  remote's card and screen are PR #946, on the media fields of `device_state` from #944). No
  remote plugin repeats it. Until it is merged, an app reads the media fields with
  `devices.state`, or follows the `device_state` event. Once it is, two gateway rows follow it,
  nothing more: `media.now_playing` (the device the Hub selects for the running activity, with
  its fields) and `media.control` (one of the standard controls, `Play` to `Repeat`, through the
  Hub's own routing, `POST /api/media/control`, with the permission `media`). A Hub plugin that
  fills those fields (Kodi, for example) is a Hub plugin, not a remote plugin. While an app runs,
  the remote's keys go to the app, also the transport keys #959 routes to the media device; an
  app that wants them to act passes them on with `media.control`.
- **Activity pages.** An app whose `entries` lists `activity` shows first in the Apps picker
  while an activity runs. It opens with `HNG_ENTRY=activity` and `HNG_ARGS=<activity id>`. The
  Activities and Devices keys leave it, as any app. It is not stopped when the activity ends
  elsewhere, so an app that cares follows `activity_state`.
