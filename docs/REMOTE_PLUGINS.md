# Remote plugins: themes and apps for the screen remotes

Packages for the touchscreen remotes (Harmony Elite, Companion-less screen remotes): **themes**
(data only: colours, fonts, images) and **apps** (a program that runs on the remote beside
`remote_ui`). Only remotes on the Linux 6.18 system take them; the built-in themes keep working on
the stock kernel. Hub plugins are another thing (docs/PLUGINS.md): they run on the Hub.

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
| SDK for apps | `sdk/remote-plugins/` |

## 1. Package

A `.tar.gz` of at most 1 MB (3 MB unpacked, 160 files, 4 folder levels):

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
| `permissions` | App only: the gateway services it may call (section 4) |

## 2. Themes

A theme package is the folder a built-in theme has in `remote/themes/<name>/`, plus
`manifest.json`: `theme.json` (palette, layout, fonts, wallpaper), `.faa` fonts and PNGs. It is
installed into `/data/themes/<id>/`, so day/night switching, font sizes and the theme picker just
work. The folder's `manifest.json` is what marks it as a plugin theme: the remote never installs
over, or removes, a theme folder without one (a built-in one).

- **Reserved names.** `classic` and every built-in theme (`colourful`, `dark`, `light`, `aurora`,
  `dusk`, `tide`, `original`, `original-*`) and the shared folders (`icons`, `custom`) are refused
  as ids: a remote firmware update replaces the built-in folders.
- **`assets`.** A variant may take the fonts and icons of a built-in theme (`"assets": "original"`)
  or its own; never those of another plugin theme, which could be removed under it.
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
  `GET /api/remote-plugins?live=1` compares it with the remote's own list.
- Factory reset of the remote removes every plugin, the apps' data and the themes.

## 4. Marketplace

`GET /api/remote-plugins/catalog` reads the repositories, the official one first:
`https://raw.githubusercontent.com/Harmony-NG/harmony-ng-remote-plugins/main/repository.json`
(the GitHub repository is to be created). The Hub keeps the catalog for 10 minutes in `/tmp`.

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
  beside it, the Ed25519 signature (128 hex characters) with the release key that also signs the
  firmware. A catalog whose signature does not match is refused; the last verified entries stay.
- `"catalog": "remote-plugins"` is required in every repository: the same key signs the Hub
  plugin catalog, and this field keeps one from passing for the other. The Hub plugin manager
  also refuses any package whose manifest has a `target` other than `hub`.
- An admin may add up to 7 more repositories (`POST /api/remote-plugins/repositories`, sign-in
  on): read unsigned, their entries are marked `"verified": false`, and an id the official
  catalog has always installs from the official catalog.
- Every install from a catalog is checked against the entry's `sha256` before anything else.
- Entries need `id`, `type`, `version`, an `https://` `url` and `sha256`; others are dropped.

The web app shows the catalog under Settings > Remotes > a remote > Themes and apps, with the
themes and apps the Hub installed on that remote, and installs from a file.
