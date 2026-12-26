# Harmony-NG Plugin Architecture & Developer Guide

Harmony-NG features a lightweight, decentralized **Plugin System & Community Marketplace**. This allows adding community-maintained device integrations (such as **Roku ECP**, **PlayStation 5 Bluetooth Wake**, and **Android TV / Google TV**).

Official plugin repository: [**https://github.com/Harmony-NG/harmony-ng-plugins**](https://github.com/Harmony-NG/harmony-ng-plugins)

---

## Table of Contents

1. [Architecture & Design Principles](#architecture--design-principles)
2. [Where a Change Belongs: Core, Template or Plugin](#where-a-change-belongs-core-template-or-plugin)
3. [User Guide](#user-guide)
   - [Accessing the Marketplace](#accessing-the-marketplace)
   - [Installing & Managing Plugins](#installing--managing-plugins)
   - [Adding Community Repositories](#adding-community-repositories)
   - [Creating a Plugin Device in Device Studio](#creating-a-plugin-device-in-device-studio)
4. [Developer Guide](#developer-guide)
   - [Start from the Template](#start-from-the-template)
   - [Plugin Package Structure](#plugin-package-structure)
   - [Manifest Specification (`manifest.json`)](#manifest-specification-manifestjson)
   - [Process Lifecycle & Supervisor](#process-lifecycle--supervisor)
   - [UNIX Domain Datagram IPC Protocol](#unix-domain-datagram-ipc-protocol)
   - [Events from the Hub](#events-from-the-hub)
   - [Pairing Protocol](#pairing-protocol)
   - [Bluetooth Helpers (`BLEADV:`, `adv`, `bt_page`)](#bluetooth-helpers-bleadv-adv-bt_page)
   - [Action Lifecycle & Debounce Rules](#action-lifecycle--debounce-rules)
   - [Target Architecture & Cross-Compilation](#target-architecture--cross-compilation)
   - [Packaging & Testing](#packaging--testing)
   - [Publishing to a Repository](#publishing--distribution)
   - [Security](#security)
5. [Reference Plugins](#reference-plugins)

---

## Architecture & Design Principles

### 1. Minimal Flash Space & Low Overhead
The Harmony Hub (Atheros AR9330 SoC, MIPS 24Kc) operates with limited flash and RAM. To prevent memory exhaustion and binary bloat:
- Core `hub_daemon` remains a micro-daemon (< 650 KB).
- Plugins run as independent, standalone processes (lightweight shell scripts, micro-daemons in C/C++, or small interpreters).
- No statically linked runtimes (Python, Node.js, or heavy frameworks).

### 2. Zero Flash Wear During Operation
The Hub uses JFFS2 on SPI NOR flash, which is shared with the CC2544 RF transceiver. Writes to NOR flash are slow and cause flash wear.
- All plugin runtime artifacts (UNIX sockets, logs, status files) live exclusively in **RAM tmpfs** under `/tmp/plugins/`.

### 3. Non-Blocking, Isolated IPC
- Commands are dispatched from `hub_daemon` to plugins via **UNIX domain datagram sockets** (`AF_UNIX`, `SOCK_DGRAM`) at `/tmp/plugins/<plugin_id>.sock`.
- The send never waits (`MSG_DONTWAIT`). If a plugin is unresponsive or stopped, the core daemon continues immediately without locking the activity orchestrator or remote sync.

### 4. Process Supervisor & Crash Recovery
- `hub_daemon` starts each plugin itself (`fork()` and `exec` of the manifest's `entrypoint`) and keeps its pid. No pid file decides what runs or what is killed.
- `hub_daemon` checks enabled persistent plugins (all but [on-demand](#on-demand-lifecycle-on_demand-true) ones) every 10 seconds via a background watchdog tick, which reaps an exited plugin (`waitpid`) and logs its exit status.
- If an enabled persistent plugin crashes, it is automatically restarted. A plugin that keeps dying is restarted with a growing gap (20 s, 40 s, … up to 5 minutes); the gap resets once it stays up for a watchdog period. `GET /api/plugins` reports the count as `restarts`.
- A plugin stopped on request (stop, disable, uninstall) is not restarted by the watchdog; `GET /api/plugins` reports it as `stopped`. Start, restart or enable clears it; for an on-demand plugin the next command does too, so only a disable keeps it off.
- When plugins are stopped or restarted, `hub_daemon` follows strict **Rule 1 termination discipline**: `SIGTERM` to the plugin's process group (the plugin and any helper it started), up to 1 second for the plugin to exit, then `SIGKILL` to the plugin itself (not the group). A helper of the group keeps its `SIGTERM` and is not signalled again while it runs its `EXIT` trap; it gets `SIGKILL` only if it is still there 8 seconds later. A shutdown signals all plugins at once, so it takes at most 2 seconds in total.
- One start, stop, restart, enable or disable per plugin at a time: a second one while the first runs answers HTTP 409 and changes nothing.
- Plugin processes `hub_daemon` does not track (helpers of a plugin that died, a plugin left by a `hub_daemon` that was killed) are found by the `HARMONY_PLUGIN_ID` and `HARMONY_SOCKET` in their environment. Before the plugin starts again, and on stop and uninstall, they get one `SIGTERM`, and `SIGKILL` 8 seconds later if they are still there; nothing waits for them (a watchdog restart does not hold the main loop). At `hub_daemon` start they get the same `SIGTERM`, and the plugins start without waiting for them. `hub_daemon` itself and the processes that started it are never taken. `init.sh stop` stops `hub_daemon` with `SIGTERM` (which stops its plugins), gives plugin processes still left up to 5 seconds to exit, then sends `SIGTERM`, and `SIGKILL` 1 second later.
- An update interrupted by a power cut (between the swap of the old and the new folder) is put back in place when `hub_daemon` starts.

---

## Where a Change Belongs: Core, Template or Plugin

Core generally takes code that many kinds of devices can use. What one brand or model needs goes in a device template or a plugin. When neither can do what a device needs, core gets the smallest generic hook that lets them.

| What it is | Where it goes | Examples |
|---|---|---|
| Values for one model: ports, command payloads, IR codes known to work, the Bluetooth identity a host expects, setup text | A **device template** in [harmony-ng-plugins](https://github.com/Harmony-NG/harmony-ng-plugins) (`devices/<id>.json`, format in its `devices/README.md`) | The Hisense M2SE Pro template sets `bt.settings` (`vendor_id`, `product_id`, `name`) |
| Code for one kind of device: a network protocol, pairing, polling, state reports | A **plugin** (this guide) | `samsung-tv`, `denon-avr`, `ps5-wake` |
| A mechanism many devices can use: a transport, a device setting, an event, a field a template or plugin fills in | **Core**, in a way that changes nothing for Hubs that do not use it | `btVendorId`, `btProductId` and `btName` on a Bluetooth device ([API.md 3.2](API.md#32-save-device)); Consumer usages without a name passed on as `consumer_0x00ab` |
| The Hub's own radios and what they speak: IR, RF, the Bluetooth stack, pairing, and standard HID input (keyboards, Consumer Control remotes) | **Core**, documented so users can pair and map such an input themselves | A BLE remote or keyboard as a Hub input ([README](../README.md#supported-remote-hardware)); numbered Bluetooth input slots, agreed in [#906](https://github.com/Harmony-NG/harmony-ng/issues/906) and not built yet |

An input that does not send standard HID reports needs an issue first. We decide there where its decoder goes.

A change to core, the web app and the legacy web UI included, follows these rules:

1. **No new values for one brand or model in core.** A new core pull request carries no names, vendor or product ids or key lists that only one brand or model needs: a template, a plugin or the user's settings bring them. Names from published standards, such as the HID usage tables, are not brand values. Core has such code from before this rule (the PS3 BD Remote profile, the default Harmony identity). It stays, and it is not a precedent. When something for one brand can only run inside a core daemon, we decide in the issue how much of it goes in core.
2. **What works today keeps working.** A new setting changes nothing on a Hub that does not set it. Names, maps and stored settings keep their meaning. A value in a stored file that cannot be used is left out, and the default applies.
3. **Pass on, do not drop.** A value the Hub has no name for, such as a button code, is passed on under a generic name built from the code (`consumer_0x00ab`: four lowercase hex digits), which a key map, Home Assistant or a plugin can use. Names the Hub already gives stay. When a code gets a proper name later, the lookup accepts both names, so saved maps keep working.
4. **A setting lives with what it describes.** What a Bluetooth host must see is a setting of that host's device in `devices.json`; what a remote sends belongs to that remote's input slot (agreed in [#906](https://github.com/Harmony-NG/harmony-ng/issues/906), not built yet). A setting is Hub-wide only when it is the same for every device.
5. **Users can set it without a template.** A field a template fills in can also be set in the web app and through the API. The API answers `400` for a value it refuses, also when a template sent it.
6. **Both sides are documented.** The core pull request updates `docs/API.md` and `docs/openapi.yaml` as [CONTRIBUTING.md](../CONTRIBUTING.md#code-and-documentation) asks. The template or plugin pull request documents the new field and says which Hub releases read it (before that release exists: the last release that does not), since older Hubs ignore it. A plugin that needs the hook sets `min_harmony_version`.
7. **No screen for one brand or model.** The web app and the legacy web UI draw a plugin's settings from its manifest (`config_fields`), its pairing dialog from `pairing`, and a template's setup form from `setup.fields`. A core hook gets a generic screen, as the advertised identity of [#932](https://github.com/Harmony-NG/harmony-ng/pull/932) did under **Device settings → Bluetooth**. The web app has such screens from before this rule (the Homatics B25 pages under **Settings → Bluetooth → Bluetooth remote**). They stay, and they are not a precedent.

To propose one:

1. Open an issue that says what the device needs, why a template or plugin cannot do it today, and the smallest generic hook that would let it. Agree on it there.
2. Send the core pull request, then the template or plugin pull request that uses it, each linking the other. The second one is merged after the core one.
3. Say in both pull requests what was tested. A hook made for one device is tested with that device before the merge, by you or by someone who has it.

**Example:** [#893](https://github.com/Harmony-NG/harmony-ng/issues/893) (a Hisense projector and its BLE remote). We split it in two: what the Hub advertises to the projector (output) and what the remote sends (input). Neither needed a plugin. The core pull request [#932](https://github.com/Harmony-NG/harmony-ng/pull/932) added the per-host Bluetooth identity as device settings and passes Consumer usages without a name on as `consumer_0x00ab`. The Hisense values went into a device template ([harmony-ng-plugins#59](https://github.com/Harmony-NG/harmony-ng-plugins/pull/59)). The Consumer map of each remote comes with the Bluetooth input slots of [#906](https://github.com/Harmony-NG/harmony-ng/issues/906).

---

## User Guide

### Accessing the Marketplace
Open the web app (`http://<YOUR_HUB_IP>:8089`) and go to **Settings**, **Plugins**.

In the legacy web UI (`/index.html`) and the Android companion app: tap the **Menu Drawer** in the upper left and select **Plugins & Marketplace** (or the card on the Settings Overview screen).

### Installing & Managing Plugins
The Plugins page has three tabs, **Installed**, **Marketplace** and **Repositories**:
- **Installed**: Shows all installed plugin daemons, their running state, PID, version, and controls:
  - **Enabled** (Starts with the Hub): Disabling a plugin prevents it from starting on boot.
  - **Start / Stop / Restart**: Instantly control the live process.
  - **Uninstall**: Stops the daemon and removes its folder, its state in `/data/harmony/plugin-data/<id>` (pairing keys) and its log. Refused while a device uses the plugin.
- **Marketplace**: Browse community plugins from configured repositories.
  - Click **Install** for 1-click installation.
  - If a newer version is released, an **Update to v…** button appears automatically.
  - **Dual-Path Resilience**: The installer attempts direct download on the Hub. If the Hub cannot download the archive (HTTP 502: no route to the host), the web app downloads it in the browser and uploads it with the catalog's SHA-256, which the Hub checks. This works only where the host allows cross-origin reads (`raw.githubusercontent.com` does, GitHub release assets do not). A refusal (checksum, authentication, flash space) or a timeout is never retried from the browser.
- **Repositories**: The catalogs the marketplace reads. Paste the address of a `repository.json` and click **Add repository**.
- **Upload an archive**: In the web app, use **Upload an archive** under **Install another way**; in the legacy web UI, click **Upload Archive (.tar.gz)** in the top bar. It installs a custom plugin `.tar.gz` package directly. An upload without a SHA-256 is a dev install. The archive may be at most 1 MB.
- **Authentication**: a plugin runs as root on the Hub. Install, pull and repository changes are refused (HTTP 403) while authentication is off. All plugin routes, `GET /api/plugins` included, need the admin role, except `GET /api/plugins/app-themes` (any signed-in user: see [App themes](#app-themes)).
- **Space**. The complete download and unpacked files still have to fit in temporary storage. The Hub stages the replacement beside the installed version and keeps a 256 KiB reserve on the plugin partition. Only one install can run at a time (HTTP 409 for a second one).

#### Which release gets installed

The Hub matches a marketplace download to its repository, plugin ID, version and SHA-256. A pull uses the installed plugin's repository. Several catalog entries may list the same archive under different plugin IDs or versions: the ID and version in its manifest pick the entry. When the same release appears under two mirrored repositories, an already-installed plugin uses its recorded repository as a tie-breaker; a fresh install stops before choosing a repository by catalog order. When one address is listed with two different checksums and the caller sends no `sha256`, the Hub stops (an explicit `sha256` selects the matching entry). While an installed plugin's repository is still configured, installs from another repository are refused; removing the old repository allows switching to a new configured repository. Uncataloged checksum-only installs or uploads are always refused for a plugin installed from a repository. A browser upload with only a checksum recovers its source from the matching entry in the cached catalog (using the installed repository as a tie-breaker on mirrors). Development pulls keep the original plugin ID.

#### Updating a plugin with little free space

Use **Update** to keep the plugin's data, including its pairings. Uninstalling first deletes that data. An update keeps a disabled plugin disabled and a manually stopped plugin stopped. If space runs out during staging, the installed plugin stays in place. Free space elsewhere and try again.

The Hub can share identical regular files at the same path between the two versions. It compares the bytes again after the old process stops. A file that cannot be shared needs room for a full copy. When the plugin partition is JFFS2, the Hub can also check the remaining space as it writes an update in batches of up to 64 KiB. On the 6.18 Hub this is the flash under the root overlay, which the Hub finds through the mount table. A plugin folder on a USB stick (ext4) has no batches. This can help with compressible files. A smaller download does not guarantee the update will fit. A first install always needs room for a full copy.

If the new version of an update cannot start, the Hub puts the installed version back and starts it again, and the update answers an error. A first install that cannot start stays installed and not running; the watchdog tries again, as before.

An update that was cut (power loss) or that failed to put either version back leaves hidden `.<id>.new` or `.<id>.old` folders. The Hub puts a version back in place at start-up and before the next install of that plugin (and uninstall removes those leftovers too), so installing again is enough. Non-directory leftovers are removed automatically; if a recovery rename still fails or the `<id>` entry is not a directory (for which uninstall answers 404), the install answers "A previous plugin update could not be recovered; check the plugin folder and try again".

The existing admin-only `GET /api/plugins` response adds optional fields under `storage` for clients that show space estimates.

| Field | Meaning |
| --- | --- |
| `reserve_bytes` | Space the installer sets aside for other data. |
| `reuse_unchanged` | The installer can try to share identical files. Every Hub with this field answers `true`; actual savings depend on the installed files and filesystem. |
| `update_window_bytes` | Maximum batch size for low-space updates. Present only when the plugin partition supports batches (JFFS2). The total space needed can be much larger. |

Older Hubs may omit these fields. Let the Hub make the final space check. A successful switch means the files were staged and the requested start was accepted. It does not confirm that a plugin stays healthy or that it understands the previous version's data.

### Adding Community Repositories
1. Go to the **Repositories** tab in the Plugins view.
2. Enter the URL of a community `repository.json` catalog (e.g. `https://raw.githubusercontent.com/.../repository.json`).
3. Tap **+ Add Repo**. The Marketplace catalog updates immediately.

### Creating a Plugin Device in Device Studio
Once a plugin is installed (e.g. `roku-ecp`, `android-tv`, or `ps5-wake`):
1. Navigate to **Device Studio** -> **Add Device**.
2. Open the **Device Type** dropdown: installed plugins appear under the **Community Plugins** group (e.g. `Roku Player / TV (Plugin)`).
3. The UI automatically displays the custom configuration fields defined by the plugin (e.g. *IP Address*, *Port*, *Bluetooth MAC*).
4. Tap **Create Device**. Default commands are automatically generated and linked to the plugin.
   The device is stored with `"plugin": "<id>"` (and type `plugin:<id>` or its own type text). Only that field, or a type `plugin:<id>`, makes a device a plugin device: a free-text type that happens to match a plugin's `device_type` or `display_name` does not.
5. The device can now be assigned to any Activity, physical button, or Home Assistant automation.

---

## Developer Guide

### Start from the Template
Do not start a C plugin from an empty file. The plugins repository has a working one to copy, [`template/`](https://github.com/Harmony-NG/harmony-ng-plugins/blob/main/template/README.md), and shared headers in `common/` for the parts every plugin needs: the socket and the datagrams, events, device state, Wake-on-LAN, TLS and WebSocket. CI builds and tests the template with the other plugins.

1. Fork and clone [harmony-ng-plugins](https://github.com/Harmony-NG/harmony-ng-plugins) and copy `template/` to a folder with your plugin's ID.
2. Rename `manifest.template.json` to `manifest.json` and describe your plugin in it ([Manifest Specification](#manifest-specification-manifestjson)).
3. Replace `send_key()` with your device's protocol.
4. Add the plugin to `build_plugins.sh`, and its test to `scripts/run_host_tests.sh`. The template's test shows how to test against a fake device.
5. Build with `./build_plugins.sh`, try it on a Hub ([Packaging & Testing](#packaging--testing)) and publish it ([Publishing & Distribution](#publishing--distribution)).

The [template's README](https://github.com/Harmony-NG/harmony-ng-plugins/blob/main/template/README.md) has these steps in detail, the list of the shared headers and the rules a plugin must keep. The rest of this guide is the reference: what the Hub sends, what it expects, and what the manifest can hold. A plugin without the template works too, as long as it follows this guide.

### Plugin Package Structure
A plugin distribution is a compressed archive (`.tar.gz` or `.tgz`) containing:

```
my-plugin/
├── manifest.json          # Plugin metadata, device definitions, configuration schema
└── bin/                   # Binaries, scripts, or assets
    └── my_daemon          # The entrypoint: started and stopped by hub_daemon
```

### Manifest Specification (`manifest.json`)
The `manifest.json` file defines the plugin identity and how it appears in the WebUI and Device Studio:

```json
{
  "id": "roku-ecp",
  "name": "Roku ECP Controller",
  "version": "1.0.0",
  "author": "Harmony-NG Community",
  "description": "Control Roku streaming boxes and Roku TVs over local Wi-Fi via External Control Protocol (ECP)",
  "homepage": "https://github.com/Harmony-NG/harmony-ng-plugins",
  "entrypoint": "bin/roku_ecp",
  "device_definition": {
    "device_type": "roku",
    "display_name": "Roku Player / TV",
    "config_fields": [
      {
        "key": "ip_address",
        "label": "IP Address",
        "type": "string",
        "placeholder": "192.168.1.50"
      },
      {
        "key": "port",
        "label": "Port",
        "type": "number",
        "default": 8060
      }
    ],
    "default_commands": [
      { "name": "Home", "keyCode": "PLUGIN:roku-ecp:Home" },
      { "name": "Back", "keyCode": "PLUGIN:roku-ecp:Back" },
      { "name": "Select", "keyCode": "PLUGIN:roku-ecp:Select" },
      { "name": "DirectionUp", "keyCode": "PLUGIN:roku-ecp:Up" },
      { "name": "DirectionDown", "keyCode": "PLUGIN:roku-ecp:Down" },
      { "name": "DirectionLeft", "keyCode": "PLUGIN:roku-ecp:Left" },
      { "name": "DirectionRight", "keyCode": "PLUGIN:roku-ecp:Right" },
      { "name": "Play", "keyCode": "PLUGIN:roku-ecp:Play" },
      { "name": "PowerOff", "keyCode": "PLUGIN:roku-ecp:PowerOff" }
    ]
  }
}
```

#### Manifest Fields Reference

| Field | Type | Description |
| :--- | :--- | :--- |
| `id` | `string` | **Required.** Unique identifier (alphanumeric, hyphens, underscores; 1–63 chars). Must match directory name. `ha` and `hub` are reserved: `ha` names Home Assistant as the reporter of device state reports (docs/API.md 13.4), and `hub.sock` is the Hub's own socket (`HARMONY_HUB_SOCKET`). No install takes them, and a plugin with such an id installed by an older firmware is not started. |
| `name` | `string` | Human-readable plugin title. |
| `version` | `string` | **Required.** Semantic version string (e.g. `1.0.0`). |
| `author` | `string` | Author or organization name. |
| `description` | `string` | Short summary of plugin capabilities. |
| `homepage` | `string` | URL to source repository or documentation. |
| `entrypoint` | `string` | **Required for executable device plugins.** Relative path of the binary or script the Hub runs (it must be in the archive). Forbidden on data-only remote input and output plugins. |
| `on_demand` | `boolean` | *(Optional)* When `true`, the plugin is not started at boot or restarted by the watchdog; it is started on demand when a command or pairing request arrives and exits when done. Not together with `events`. See [On-Demand Lifecycle](#on-demand-lifecycle-on_demand-true). |
| `files` | `array` | *(Dev installs)* Relative paths the dev install downloads next to `manifest.json`. |
| `pairing` | `object` | *(Optional)* Pairing: `supported`, `type` (`pin_display`, the default, `confirm` or `listen`), `requires_host` (default true; false for `listen`), `timeout_s` (default 15, at most 60) and the dialog texts (`title`, `button_label`, `description`, `instructions`, `host_label`, `prompt`, `pin_length`). See [Pairing Protocol](#pairing-protocol). |
| `device_definition` | `object` | *(Optional)* Schema for devices created using this plugin. `config_fields`, when present, is an array of objects, each with a string `key`. `default_commands` are added to newly created devices and shown in the legacy web UI's device editor picker; `optional_commands` are selectable in the legacy web UI's device editor picker without being added to new devices by default. Firmware older than this feature ignores `optional_commands`, so they do not appear there; also note `manifest.json` is capped at 32 KB (a larger one is refused with "manifest.json is larger than 32 KB"; a development install downloads at most 256 KB of it, and a larger download fails with "Failed to download manifest.json from URL"). Entries in either list may have `"range": [min, max]` (see `value` below) and an infrared alternative, `irKeyCode` and `irWhen` (see [Infrared alternative of a command](#infrared-alternative-of-a-command-irkeycode-irwhen)). |
| `requires_libs` | `array` | *(Optional)* File names of the Hub's shared libraries the binary links, e.g. `["libbearssl.so.0"]` (see "Using TLS: the shared BearSSL" below). |
| `needs` | `array` | *(Optional)* Parts of the Hub that are off until a plugin needs them. `"ipv6"`: IPv6 is not loaded on a Hub until a plugin that needs it starts. The start then writes `/data/harmony/ipv6`, so IPv6 loads at every boot, and loads it at once (addresses come with the next router advertisement). Its addresses are random and new at each boot (and when a USB network adapter is plugged in again), not built from the MAC: do not count on a fixed address. When no enabled plugin needs it any more (the last one is disabled, uninstalled, or updated to a version without the need), the marker goes and IPv6 is off from the next boot. A Hub Pro 2400 gets IPv6 only from the next boot after the first start (its Ethernet bridge loads the module disabled). Harmony-NG itself stays on IPv4, but once IPv6 is on any installed plugin that listens on `[::]` is reachable over it too, also one that does not need it (see [Security](#security)). A Hub that cannot load IPv6 (stock or older firmware, or programs newer than its kernel) refuses the plugin at install, as it does any other value. A Hub from before this field ignores it and starts the plugin without IPv6, so set `min_harmony_version` to the first release with `needs`. |
| `events` | `array` | *(Optional)* The events the Hub sends to the plugin's socket, e.g. `["config_changed", "command_sent", "device_state"]`. 1 to 16 names of at most 63 bytes, else the install is refused. Not for theme, remote input and output plugins. See [Events from the Hub](#events-from-the-hub). A Hub without the capability `plugin_events` ignores the field. |
| `min_harmony_version` | `string` | *(Optional)* The oldest Harmony-NG the plugin runs on, e.g. `"4.0.0"` (a build for the Linux 6.18 system). An older Hub refuses to install or update it, and the marketplace shows "Needs Harmony-NG ..." instead of the install button (the entry gets `compatible: false`). Digits and dots only: any other value (`4`, `"four"`) is refused. Put it in the repository entry too, so the marketplace shows it before a download (the Hub decides on the manifest of the downloaded archive). |
| `platform` | `string` | *(Optional)* The platform the plugin's binaries were built for: `"v4"` (Bootlin 2017.05, uClibc-ng 1.0.24, 32-bit `time_t`) or `"v4-time64"` (Bootlin 2026.08-1, uClibc-ng 1.0.59, 64-bit `time_t`); no field means `"v4"`. The Hub installs and starts only a plugin of its own platform, so after an update to the other platform an installed plugin is not started until it is updated. The marketplace offers the build for the Hub's platform as that update also at the same version, so a rebuild for the other platform needs no version bump. The 64-bit `time_t` is an ABI break the loader cannot catch (the library names are unchanged). A plugin with no binary of its own (shell script, remote input data, or output plugin data) sets `"any"`. Put the field in the repository entry's release block too, with `min_harmony_version`: Hubs from before this field ignore it and check only the version. |
| `kind` | `string` | *(Optional)* `"device"` (default) or `"remote"`. `GET /api/plugins` reports `"app-theme"` for a manifest with `app_theme` ([App themes](#app-themes)). What makes a data-only input profile is `remote_definition`, not this field: `GET /api/plugins` reports `kind: "remote"` and no `pid` for a manifest that has one. The Hub installs and runs an executable plugin that says `"kind": "remote"` without `remote_definition` like any other, and reports it as `kind: "device"`; the marketplace lists an entry with `"kind": "remote"` only from the official repository. |
| `remote_definition` | `object` | *(Remote input plugins)* Declarative report decoder for a Hub-implemented transport (`classic-hid-input-v1`). See [Remote input plugins](#remote-input-plugins). |
| `output_definition` | `object` | *(Output plugins)* Data-only device plugin whose commands are sent over a Hub-implemented transport (`bluetooth-bd-v1`). See [Output plugins](#output-plugins). |
| `app_theme` | `object` | *(App themes)* Data-only theme for the web and mobile app: `base` and `tokens`. See [App themes](#app-themes). |

The Hub refuses an install whose manifest has no safe `id` or a reserved id (`ha`, `hub`), no `version`, a device plugin missing a valid `entrypoint` in the archive (or a data-only remote/output plugin declaring `entrypoint`), an invalid `remote_definition` or `mapper.image` that is not a 64-char lowercase hex SHA-256, an invalid `output_definition`, a non-boolean `on_demand`, or `"on_demand": true` together with `events`, malformed `config_fields`, a `default_commands` or `optional_commands` range that is not two integers with min <= max, a `default_commands` or `optional_commands` `irKeyCode` that is not a non-empty string or `irWhen` that is not a config key (letters, digits, `_` or `-`, at most 63), a sequence with wrong steps (see [Command sequences](#command-sequences-macrosteps)), or a `requires_libs` entry that is not in `/data/harmony/lib` (a Hub on older firmware: update it first), or a `platform` that is not the Hub's own (or `any`), or a `needs` entry the Hub does not provide, or an `events` field that is not an array of 1 to 16 strings of 1 to 63 bytes.

#### Remote input plugins

A **remote input plugin** (`"kind": "remote"`, `"platform": "any"`) is a data-only archive containing only `manifest.json`. It has no `entrypoint`, `files`, `dev_files`, `needs`, `events`, `on_demand`, or `device_definition`. The Hub parses `remote_definition` into a bounded lookup table (`remote_input_t`) published in tmpfs (`/tmp/plugins/classic-input.bin`, owner in `/tmp/plugins/classic-input.owner`) and decodes incoming reports directly in `hub_btstack` (`bt_classic_input.c`). Data-only plugins install from an archive, not the raw dev-install URL path.

- **Transport**: Only `"classic-hid-input-v1"` (Classic Bluetooth HID input channel) is supported today. One remote input plugin holds the Classic HID channel at a time; a second valid one starts queued (`running: false`) and the watchdog activates it when the holder stops.
- **Fields**: `report` (`id`, `length` <= 64, `key_offset` >= 2, `state_offset` >= 2, `down`, `no_key`), `buttons` (up to 64 two-digit lowercase hex codes -> `[a-z0-9_-]` names, 1–23 chars), optional `code_space` (what the key codes mean: `"ps3-bd"` for the BD Remote's own codes, which `"classic:*"` passthrough needs; 1–23 of `[a-z0-9_-]`), optional `pairing` (`cod` 0..`0x1FFF` default `0x050C`, `inquiry` `"limited"`/`"general"` default `"limited"`, optional `pin` 1–16 ASCII digits), and optional `mapper` (`version: 1`, optional `image` lowercase 64-char hex SHA-256, optional `labels`/`layout`).
- **Catalog policy**: Community repositories cannot list remote plugins (checked by manifest content, not just `kind`); only the verified official repository (`Harmony-NG/harmony-ng-plugins`) may advertise them. Admin local uploads and checksum-pinned URLs remain supported.
- **Lifecycle**: `GET /api/plugins` reports `kind: "remote"` and `running: true|false` without a `pid`. Disabling or uninstalling stops decoding and retains the saved handset address and remote key map.

#### Output plugins

An **output plugin** is a data-only **device** plugin (`"kind": "device"`, `"platform": "any"`) whose archive contains only `manifest.json` and whose commands the Hub sends on a transport it implements itself. For `"transport": "bluetooth-bd-v1"`, the Hub pairs with a PlayStation 3 as Sony's BD Remote Control (`pairing_profile: "ps3"`) and each command in `device_definition.default_commands` has a `keyCode` of the form `PS3:<2 hex digits>` (the `ps3-bd` code space of remote input plugins).

- No `entrypoint`, `files`, `dev_files`, `needs`, `events`, `on_demand`, `requires_libs`, `remote_definition`, or `optional_commands` are allowed. Data-only output plugins also install from an archive, not the raw dev-install URL path.
- Nothing runs as a process: an enabled output plugin reports `running: true` with no `pid`. Stopping or disabling an output plugin blocks sends to its `PS3:` commands until started/enabled again.
- With a remote input plugin whose `code_space` is `"ps3-bd"`, `"classic:*"` passthrough forwards keys directly by `keyCode` ([API.md 6.2c](API.md#62c-classic-hid-remote-passed-through-to-a-compatible-output-device)).

Reference manifests for both (`ps3-bd-remote` and `ps3`) live in `Harmony-NG/harmony-ng-plugins`.

#### App themes

An **app theme** is a data-only plugin (`"platform": "any"`) whose archive contains only `manifest.json`: the colours, and optionally the corner radii, of the Hub's web and mobile app (`app/ui`). It is the `app_theme` object:

```json
{
  "id": "ocean",
  "name": "Ocean",
  "version": "1.0.0",
  "platform": "any",
  "description": "Deep blue with a cyan accent.",
  "app_theme": {
    "base": "dark",
    "tokens": { "--canvas": "#06141f", "--card": "#0d2433", "--primary": "#3cc8f0", "--on-primary": "#002233" }
  }
}
```

- `base` is `"dark"` or `"light"`: the built-in theme the tokens go over. A token the theme leaves out keeps the base theme's value.
- `tokens`: 1 to 96 CSS custom properties. A name is `--` and lower case letters, digits and hyphens; a value is at most 64 characters of letters, digits, spaces and `# % . , ( ) / -`, with no function but `rgb()`, `rgba()`, `hsl()` and `hsla()`, and a `#` only as a whole hex colour of 3, 4, 6 or 8 digits (`#12345` is refused at install). So a theme cannot load a file, reach another property or break out of its value. The app applies only the tokens it lets a theme set (`APP_THEME_TOKENS` in `app/ui/src/lib/design/app-theme.ts`: the colour tokens and `--radius-chip`, `--radius-key`, `--radius-card`, `--radius-sheet` of `tokens.css`) and ignores the others, so a theme made for a later app still works. It also leaves out a value the browser does not take for the token (`CSS.supports`: a colour, or a length for a radius), which then keeps the base theme's value: a wrong value would otherwise make every rule that uses the token invalid.
- Readability is the author's part: the Hub and the app do not check contrast. Keep these pairs readable (at least 4.5:1 for text, 3:1 for the focus ring and borders; docs/UI_DESIGN.md 3.1 has the ratios of the built-in themes): `--text` and `--text-variant` on `--canvas` and `--card`, `--on-primary` on `--primary`, `--on-primary-container` on `--primary-container`, `--on-power-container` on `--power-container`, `--on-inverse` on `--inverse`, and `--primary` (the focus ring) against `--canvas`.
- No `entrypoint`, `files`, `dev_files`, `needs`, `events`, `on_demand`, `requires_libs`, `device_definition`, `remote_definition` or `output_definition`. App themes install from an archive, not the dev-install URL path.
- Nothing runs: an enabled theme reports `kind: "app-theme"` and `running: true` with no `pid` in `GET /api/plugins`. Stopping or disabling it takes it out of the app's list.
- `GET /api/plugins/app-themes` lists the enabled, valid themes for every signed-in user, not only admins (`{"ok": true, "themes": [{"id", "name", "version", "base", "tokens"}]}`). The Hub checks each manifest again for this list, so one changed by hand after the install is left out.
- The app offers them under **Settings → App → Theme**, after the built-in themes. The choice is kept on each device (`plugin:<id>`), as the built-in themes are. When the Hub does not list the chosen theme (uninstalled, disabled, or only for the moment of an update), the app shows System but keeps the choice: the theme comes back as soon as the Hub lists it again. The page shows it meanwhile as a theme that is not available; choosing System or another theme ends that.

#### Config Field Types

| Type | Description | Rendered Input |
| :--- | :--- | :--- |
| `"string"` | Text value (e.g. IP address, host, MAC) | `<input type="text">` |
| `"number"` | Numeric integer value (e.g. port, timeout) | `<input type="number">` |
| `"password"` | Sensitive string (e.g. auth token, PIN); a backup leaves its value out unless asked for it (`docs/API.md` 9.1) | `<input type="password">` |
| `"boolean"` | True / false toggle, saved as a JSON `true` / `false` (a new device gets `false` unless the field has a `default`) | `<input type="checkbox">` |

---

### Process Lifecycle & Supervisor

`hub_daemon` starts the `entrypoint` itself:

- in the plugin folder (`/data/harmony/plugins/<id>`), in its own session and process group;
- with the socket path as `argv[1]` and the environment below;
- stdin `/dev/null`, stdout and stderr to `/tmp/plugins/<id>.log` (written new at each start, appended to; `/tmp` is RAM, so `hub_daemon` empties every `*.log` of `/tmp/plugins` over 256 KB, checked every second, also while the plugin is not running);
- default signal handlers and no blocked signals (`hub_daemon` itself ignores `SIGPIPE`);
- none of `hub_daemon`'s sockets or files.

The entrypoint must **stay in the foreground** for as long as the plugin runs: do not fork into the background, do not write a pid file. When it exits, the next watchdog tick (every 10 s) sees it and restarts it (with the backoff above); an entrypoint that daemonizes is therefore started again at each backoff period, its earlier copy stopped each time. To stop it, `hub_daemon` sends `SIGTERM` to its process group, waits up to 1 second, then sends `SIGKILL` to the entrypoint; its helpers get `SIGKILL` 8 seconds after the `SIGTERM` if still there.

A restart, an update and a watchdog restart start the new instance without waiting for the old helpers: an old helper's `EXIT` trap can still run next to the new instance. An update or an uninstall removes the plugin folder while that trap runs, so a trap must not call files of the plugin folder, and must not remove a lock the new instance may have taken (create the lock with `set -C` and remove it only when it holds your own pid). At most 32 such processes are tracked at a time; more get `SIGKILL` at once.

Every process the plugin starts inherits `HARMONY_PLUGIN_ID` and `HARMONY_SOCKET` (keep them in the environment of your helpers). `hub_daemon` uses them to find plugin processes it does not track: helpers left when the plugin itself died, a copy that daemonized against the rule above, plugins of a `hub_daemon` that was killed. These get one `SIGTERM`, then `SIGKILL` if they are still there 8 seconds later: before the plugin starts again, on stop and uninstall, and at `hub_daemon` start (`init.sh stop` does the same). Keep a helper's cleanup (an `EXIT` trap) under 8 seconds. A program you start by hand in a plugin folder has neither variable and is left alone.

```c
int main(int argc, char **argv) {
    const char *sock_path = argc > 1 ? argv[1] : getenv("HARMONY_SOCKET");
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    /* unlink(sock_path); bind(fd, sock_path); then one poll() loop until SIGTERM */
}
```

#### Plugin Data
The plugin directory (`/data/harmony/plugins/<id>`) is replaced on every install, update and pull. Keep state that must survive an update (pairing, keys) in `/data/harmony/plugin-data/<id>/`.

#### Environment Variables Passed to Plugins

- `HARMONY_PLUGIN_ID`: The unique plugin ID (e.g. `roku-ecp`).
- `HARMONY_SOCKET`: The absolute path for the UNIX domain datagram socket (`/tmp/plugins/<id>.sock`).
- `HARMONY_HUB_SOCKET`: The absolute path for the Hub's inbound UNIX domain datagram socket (`/tmp/plugins/hub.sock`), used for optional command reply datagrams and device state datagrams.
- `HARMONY_EVENTS`: The events of the manifest this Hub knows and will send, separated by commas, as written there (`config_changed,command_sent,device_state:all`). Not set when the manifest has no `events`, when the Hub knows none of them, or on older firmware: the plugin then polls as before.
- `HARMONY_PLUGIN_DATA`: A directory for state that must survive updates (`/data/harmony/plugin-data/<id>`, created before the start). An install keeps a plugin's disabled state.
- `HARMONY_ON_DEMAND`: Set to `"1"` when starting a plugin with `"on_demand": true`; unset for persistent plugins and on older Hubs. A plugin may check this to exit after handling a single command or pairing session while staying a persistent daemon when unset.
- `PATH`: Extended with `/cache/bin:/data/harmony/bin:$PATH` to access modern BusyBox applets. `/cache/bin/busybox --list` prints them. Not every BusyBox applet is there: to save flash the Hub's build leaves out, among others, `rev`, `tsort`, `dos2unix`, `unix2dos`, `base32`, `uuencode`, `uudecode`, `crc32`, `sha3sum`, `xz`, `bzip2`, `diff` and `patch`.

#### On-Demand Lifecycle (`"on_demand": true`)
Plugins that only handle occasional one-shot actions (e.g. Wake-on-LAN or console wake) can set `"on_demand": true` in `manifest.json` so they do not occupy RAM while idle:
- `hub_daemon` does not start them on boot, enable, or install/update, and the watchdog never restarts them when they exit.
- When a command (`tap` or `press`) arrives for an enabled on-demand plugin, `hub_daemon` queues it to a non-blocking worker that starts the plugin, waits for `/tmp/plugins/<id>.sock` (up to 3 s), delivers the datagram, and waits for the process to exit before starting the next queued command for the same plugin. The start of a pairing goes the same way; its PIN goes to the instance that asked for it.
- At most 16 commands wait, for all on-demand plugins together, and each for at most 10 s behind a running instance. A command is refused at once when the queue is full, or when the plugin is disabled, built for another platform or without its program. One that is dropped later (too old, the plugin did not start, exited or bound no socket within 3 s, or was disabled or uninstalled) is logged, ends a reply that is waited for with `"ok": false` and a `reason`, and takes back the power state or input the Hub assumed for it. `command_sent` has already gone to other plugins then.
- `events` is not allowed: an idle plugin gets none, and one that comes before the command would end the instance.
- Stop ends only the running instance: the next command starts the plugin again. Only Disable keeps it off.
- Physical-button `repeat` and `release` events are skipped for on-demand plugins so holding a button does not spawn repeated processes.
- If an on-demand plugin stays running longer than 120 s (beyond the 60 s maximum pairing timeout), the watchdog stops it as a safety guard; `GET /api/plugins` does not report that as `stopped`.

---

### UNIX Domain Datagram IPC Protocol

When a user triggers an action (via WebUI, touchscreen remote, Companion remote, or MQTT), `hub_daemon` formats a JSON payload and sends it as an `AF_UNIX` datagram (`SOCK_DGRAM`) to `/tmp/plugins/<id>.sock`.

#### Datagram JSON Schema

```json
{
  "id": "42",
  "plugin_id": "roku-ecp",
  "device_id": "1",
  "device_name": "Living Room Roku",
  "hub_name": "Harmony Living",
  "command": "Home",
  "action": "tap",
  "value": 0,
  "ts": 123456789,
  "config": {
    "ip_address": "192.168.1.50",
    "port": 8060
  }
}
```

#### Payload Fields

| Key | Type | Description |
| :--- | :--- | :--- |
| `id` | `string` | Optional unique request ID for this command datagram. A plugin that supports reply datagrams echoes this `id` back to `HARMONY_HUB_SOCKET`. Legacy plugins ignore it. |
| `plugin_id` | `string` | Target plugin ID receiving the command. |
| `device_id` | `string` | Hub internal device ID. |
| `device_name` | `string` | User-defined display name of the device. |
| `hub_name` | `string` | The Hub's name from its settings (`hub_name`, "Hub Name" in the web UI), or `Harmony-NG Hub` when none was set (also for the old stored default `Harmony Hub`, the stock Logitech name). A plugin that registers the Hub on its device under a name (a Samsung TV's list of allowed devices) uses this one, so the user sees the Hub as they named it. A rename reaches the next datagram, without a restart. Older firmware sends no `hub_name`: fall back to `Harmony-NG Hub`. |
| `command` | `string` | Command name to execute (e.g. `Home`, `PowerOff`, `VolumeUp`). |
| `action` | `string` | Action lifecycle verb: `"tap"`, `"press"`, `"repeat"`, or `"release"`. |
| `value` | `number` | Numeric argument of the command, 0 when none was given. Set by `POST /api/ir-send` (`"value"`) and by an MQTT `command/<device>/<command>` payload that is a plain integer. A command with `"range": [min, max]` only receives values in that range: the Hub refuses others. |
| `ts` | `number` | When `hub_daemon` queued the datagram: `CLOCK_MONOTONIC` in milliseconds (same clock in the plugin). A plugin may drop a `repeat` that waited too long. |
| `config` | `object` | Configuration dictionary defined by the user in Device Studio. A device without a `config` object sends its own fields here, except `commands` and `inputs`. |

#### Delivery
`hub_daemon` sends with `MSG_DONTWAIT` and never waits for a plugin: when the plugin's socket queue is full (a plugin stuck on a slow or unreachable device), the datagram is dropped and logged as `Plugin '<id>' busy (queue full)`. A plugin must keep its receive loop short and must not block on network I/O for long.

#### Optional Reply Datagram (to `HARMONY_HUB_SOCKET`)
A plugin may confirm or refuse a command by sending an `AF_UNIX` `SOCK_DGRAM` JSON datagram to `HARMONY_HUB_SOCKET` (`/tmp/plugins/hub.sock`):

```json
{
  "id": "42",
  "ok": true,
  "reason": ""
}
```

| Key | Type | Description |
| :--- | :--- | :--- |
| `id` | `string` | **Required.** The `id` from the command datagram being acknowledged. |
| `ok` | `boolean` | **Required.** `true` if the device accepted the command, `false` if refused or failed. |
| `reason` | `string` | Optional human-readable error/refusal reason (max 127 bytes, control characters stripped). |

Two things in the Hub wait for the reply: a sequence step with `stopOnError` (up to 2 s), and a step of an activity or a power sequence with `"complete": "acked"` (up to 5 s, `docs/API.md` 4.6). For the second, `ok` `true` completes the step, and `ok` `false` is a failure the user can have retried, asked about, or end the switch. A `"complete": "verified"` step waits for the device's state instead, but an `ok` `false` ends its wait as a failure. So send the reply when the device answered, not when the datagram arrived.

Every other step of an activity or a power sequence listens for the reply without waiting: an `ok` `false` within 5 s counts as a failed step (`failedSteps`), and a power command refused that way does not count its device as switched. A plugin that sends no replies loses nothing: its commands count as sent.

#### Optional Device State Datagram (to `HARMONY_HUB_SOCKET`)
A plugin whose device has `"stateSource": "plugin"` may report device state (`available`, `power`, `input`, and display fields) to `HARMONY_HUB_SOCKET` using the exact `device_state` report format documented in `docs/API.md` section 13.4:

```json
{
  "reporter": "roku-ecp",
  "session": 1764769912000,
  "seq": 17,
  "states": [
    {
      "device": "1",
      "available": true,
      "power": "on",
      "input": "HDMI 2",
      "volume": 0.35,
      "muted": false,
      "playing": "playing",
      "app": "Netflix",
      "title": "Pilot",
      "artist": null,
      "album": null,
      "elapsed": 42,
      "duration": 2700
    }
  ]
}
```

Rules follow `docs/API.md` section 13.4: `reporter` must be the plugin's own ID (never `"ha"`), `session` increases on each plugin start, `seq` increases per report, reports are rate-limited to at most 1/sec per plugin, a heartbeat is expected at least every 30 s, and 90 s of silence marks the plugin's devices `unknown`. Optional media metadata fields (`title`, `artist`, `album`, up to 127 bytes UTF-8 without control characters; `elapsed`, `duration`, integers 0 to 2147483647 seconds; capability `device_state_media`) travel inside the same `states[]` entry so rate limiting, heartbeat, and stale expiry stay in one place. The Hub stamps `elapsedAt` (wall-clock ms, output only) alongside `elapsed` and suppresses events/MQTT republishes for smooth `elapsed` progression (emitting only when `elapsed` jumps by more than 2 s from the extrapolated position, or when another field changes). An optional `commands` object (capability `device_state_commands`) gives the state of single commands of the device, by command name, which the touchscreen remotes draw on the buttons that send them.

**The reported `input` is checked against the device's inputs** (`docs/API.md` 3.2, capability `device_inputs`). When the device has an input list, `input` must be one of its names, compared without case for ASCII letters, and it is stored as the list spells it. Any other name is dropped: the entry is applied with `input` null, `power` and the display fields as reported (the Hub logs the device and the reason, `"input is not one of the device's inputs"`; a datagram gets no answer). An `input` that is empty, longer than 63 bytes or not UTF-8 text still rejects that device's whole entry: the device goes to `unknown` until a report the Hub takes. A device without a list takes any name of 1 to 63 bytes. The user sets the names, so a plugin reads them instead of assuming its own: `GET http://127.0.0.1:8089/api/inventory` gives each device with its `inputs` (`[{"name", "command"}]`). A request from `127.0.0.1` needs no token, with or without authentication. Map the device's own input to one of those names (for example by the command the entry names), and send `"input": null` when none of them matches; read the list at each plugin start, and again when the configuration changes (the WebSocket event `config_changed`, `docs/API.md` 10.10, or the [plugin event](#events-from-the-hub) of that name).

#### Events from the Hub
A plugin that needs to know what happens on the Hub names the events in its manifest, and the Hub sends them to the plugin's own socket. There is nothing to subscribe to and nothing to renew. Capability `plugin_events` (`docs/API.md` 1.2).

```json
"events": ["config_changed", "command_sent", "device_state"]
```

In C, `common/events.h` of the plugins repository reads them: `plg_event()` tells an event from a command, `plg_json_has()` looks for a value in a list such as `linkedTo` or `files`, and `plg_event_on()` says whether this Hub sends an event. The [template](#start-from-the-template) shows all three in use.

| Event | When | What a plugin does with it |
| :--- | :--- | :--- |
| `config_changed` | Devices, activities or settings were saved (`docs/API.md` 10.10). | Reads its devices again when `files` contains `devices`, instead of once a minute. |
| `activity_state` | An activity starts, runs or stops (10.8). | Connects to a player when an activity starts, polls less when all is off. |
| `device_state` | The state of a device changed (10.13f). | Looks at its own device when a linked one changed. A bridge follows all devices. |
| `command_sent` | A command left the Hub. | Reads the power, input or volume right after a command that did not go through the plugin, such as an infrared one. |

The Hub reads the list when it starts the plugin. It ignores (and logs) a name it does not know, so a plugin made for a newer Hub still installs. `HARMONY_EVENTS` holds what is left: a plugin looks there to know whether it can poll slowly.

##### Which devices
`command_sent` and `device_state` are about one device. A plugin gets them for:

- **its own devices**: a device whose `plugin` field names the plugin, whose `plugins` has it (a Combined device, `docs/API.md` 3.10), or that has a command that goes to it. `stateSource` does not matter;
- **the devices linked to them** by the user (`linkedDevices`, `docs/API.md` 3.12), for example the TV of a soundbar. A linked device needs no plugin of its own.

A bridge that needs every device adds `:all` to the name: `"device_state:all"`, `"command_sent:all"`. Each event has its own `:all`, so a bridge can take all states without all commands. Ask for it only when the plugin's purpose needs it.

`config_changed` and `activity_state` are not about one device: every plugin that names them gets them. With `:all` they are the same.

##### The datagram
One JSON object, `{"event": "<name>", "data": {...}}`, the format apps on a touchscreen remote get (`docs/REMOTE_PLUGINS.md`, section 8). At most 4095 bytes; the Hub drops a larger one and logs it.

```json
{"event": "device_state", "data": {"type": "device_state", "seq": 91, "ts": 1764770004,
 "devices": [{"device": "3", "linkedTo": ["7"], "source": "plugin", "available": true, "power": "on", "input": "HDMI 2", "since": 1764770004, "age": 0}]}}
```

- **Look for `event` first.** A datagram with a top-level `event` is never a command, but its `data` can hold a `command` and an `action`. A plugin that searches the text for `"command"` would run it.
- `data` of `config_changed`, `activity_state` and `device_state` is the message a WebSocket client gets (`docs/API.md` section 10), with its `type`, `seq` and `ts`. A plugin gets only some of the messages, so a gap in `seq` means nothing here.
- `device_state` comes as one datagram per device: `devices` always has one entry, which can be the `removed` form. Datagrams of the same moment share their `seq`. The `removed` entry of a deleted device goes only to the plugins with `device_state:all`: the device is gone from the configuration, so it has no plugin and no links any more. Its own plugin learns it from `config_changed`. A device that is still there and only lost its `stateSource` gives a `removed` entry to its own plugin and the linked ones too.
- `linkedTo`: the ids of the plugin's own devices that this device is linked to. Absent when there are none. It is in the entry of `device_state` and in the `data` of `command_sent`.
- New fields can come at any time: ignore what you do not know.

##### `command_sent`

```json
{"event": "command_sent", "data": {"device": "3", "command": "PowerOn", "commandId": "c_5e6f7a8b",
 "transport": "ir", "action": "tap", "origin": "activity", "power": "on"}}
```

| Field | Values |
| :--- | :--- |
| `device`, `command`, `commandId`, `transport`, `plugin`, `value`, `origin` | As in the event `device_command` (`docs/API.md` 14.1), the optional ones absent in the same cases. `origin` comes without its extra fields. |
| `action` | `tap`, `press` or `release`. The repeats of a held key give no event. A `release` can come although the device got nothing for it. |
| `power` | `on`, `off` or `toggle`, for the `tap` or `press` of a power command only. A toggle is `on` or `off` when the Hub knows which way it goes. |
| `input` | For the `tap` or `press` of a command that selects an input the Hub can name: the name in the device's `inputs`. |

When it comes:

| `transport` | The event |
| :--- | :--- |
| `ir`, `ble`, `mqtt`, `plugin` | When the send returns. |
| `bt` | When `hub_btstack` has the key, without waiting for its reply. The key can go out up to 12.5 s later, or not at all (`docs/API.md` 6.9). For a key of the Bluetooth remote that `hub_btstack` sends itself (14.2): when it tells `hub_daemon` that the key went out. |
| `ha` | When the bridge has the command, without waiting for its result (`docs/API.md` 12.4): a call that Home Assistant is still running counts as failed there, and one it refuses gives an event too. |
| `http`, `tcp` | When the result is known, together with `device_command` (14.3). |

- **It does not say that the device received the command,** only that the Hub passed it on. A command the Hub could not send or skipped gives no event, and what gives no `device_command` (14.5) gives none here either. Nor does an `http` or `tcp` command that failed, also when the device got it and answered with an error. For `bt`, `plugin` and `ha`, a failure the other side reports later does not take the event back.
- A `verified` step gives it when the command goes out, not when the wait is over: this is the difference to `device_command`. A step that is sent again gives one for each send.
- **Do not wait for a `release`.** It can get lost, so end a "key is held" state by a time limit too.
- It goes to plugins only, not to WebSocket or MQTT clients. It has no `seq`.

##### Rules
1. **No echo.** A plugin gets no `command_sent` for a command that went to that plugin, and no `device_state` for a change that only its own report made. The plugin of a linked device does get both. A change the Hub made itself, such as a device that went to `unknown` after 90 s without a report, always comes.
2. **An event is a hint and can get lost.** Most of the room at a plugin's socket stays for commands: the Hub limits how many events wait for each plugin (about 25 short ones, or 13 `device_state`). A plugin that reads gets a longer burst too, because the Hub waits a moment for it. One that does not read loses what comes after that (logged at most once every 10 s per plugin). Keep a slow poll as the fallback.
3. **Events are not repeated.** What happened while the plugin did not run is gone. At its start a plugin reads what it needs over HTTP from `127.0.0.1:8089`, without a token: `GET /api/inventory`, `GET /api/activity`, `GET /api/device-state`.
4. **After an event of a linked device, read; do not send.** A plugin that answers such an event with a command can start a loop with the other plugin, and switches a device nobody asked it to switch. What belongs together at power on is the activity's job.
5. **Answer an event with one short burst of polling, not with a permanent one.** A new event starts the burst again instead of adding a second one.
6. **After a power or input command, report the state also when it stayed the same.** A device can miss an infrared command. Then nothing changes, and a plugin that reports only changes says nothing: a `verified` step has no new report to go by and ends with "device state unknown" (`docs/API.md` 4.6) instead of sending the command again (`on_fail` `retry`). So after a `command_sent` with `power` or `input`, report a change at once, and an unchanged state once, 2 to 3 s after the event. Not sooner: the device may still be switching, and the Hub takes one report a second, so an early "off" holds up the "on" that follows. The same goes for the old input. A command sent again gives a new event, and all of this starts again.

##### Example: a TV switched by infrared
1. The manifest has `"events": ["config_changed", "command_sent"]`, and the plugin polls the TV every 30 s.
2. `command_sent` with `power` `on` arrives for its device `3`.
3. The plugin reads the TV every 0.5 s, for 15 s at most, and reports the new state as soon as the TV shows it. When the TV shows no change after 2 to 3 s, it reports the old state once more (rule 6) and goes on reading.
4. A step with `"complete": "verified"` that waits for this state ends then, not at the next slow poll.

##### Example: a TV wakes its soundbar over HDMI
1. The user linked the TV (`3`) and the soundbar (`7`). The soundbar plugin's manifest has `device_state`.
2. The TV's plugin reports `on`. The Hub sends the soundbar plugin `device_state` with `"device": "3"` and `"linkedTo": ["7"]`.
3. The soundbar plugin reads device `7` now and reports what it finds. It sends the soundbar no command.

#### KeyCode Overrides
For custom keybindings, commands can specify a direct keycode override in the format:
```
PLUGIN:<plugin_id>:<subcommand>
```
When present, `hub_daemon` routes the command directly to `<plugin_id>` and sets the `command` field in the JSON payload to `<subcommand>` (the whole rest of the keyCode, any length: e.g. `PLUGIN:android-tv:app:https://www.netflix.com/title/80057281`).

#### Device fields
A plugin device in `devices.json` (and in `POST /api/device-save`) has `"plugin": "<id>"` and a `"config"` object with the values of the plugin's `config_fields`. A top-level key is copied into `config` only when the plugin's `config_fields` declare it; the UIs send `config` as one JSON field. A `plugin` that is not a safe id is refused (HTTP 400).

#### Infrared alternative of a command (`irKeyCode`, `irWhen`)
Some devices ignore some commands over their network API: Samsung TVs from 2018 on ignore the HDMI 1-4 keys. A command of a plugin device (in `default_commands`, `optional_commands`, and in the device's `commands`) may name an infrared code the Hub sends instead:

| Field | Type | Description |
| :--- | :--- | :--- |
| `irKeyCode` | `string` | An infrared code, anything an IR device's command `keyCode` may hold: a Harmony keycode (`G:<protocol>:(...)(...)():N`), a learned raw code (`F...P...S...`) or Pronto hex (`0000 ...`). |
| `irWhen` | `string` | The `key` of a `"type": "boolean"` field of the plugin's `config_fields` (letters, digits, `_` or `-`, at most 63). |

While the device's `config[irWhen]` is on (JSON `true`, a number other than 0, or the text `"true"` or `"1"`), `hub_daemon` sends the command as infrared, exactly as a command of an IR device: the same encoder, press / hold / release handling (a held key repeats until the release), `repeats` (3 when the command has none) and blaster ports (the command's own `port` 1-7, else all blasters). The plugin gets nothing for that command. A command with a `range` needs no `value` while its infrared alternative is on: the infrared send takes none. When the field is off or missing, or the command has no `irKeyCode`, the command goes to the plugin as before. A command with an `irKeyCode` but no `irWhen` always goes to the plugin: the plugin decides which config field turns the infrared code on, and the user turns it on with the checkbox the device settings show for that field.

```json
"config_fields": [
  { "key": "host", "label": "TV address", "type": "string" },
  { "key": "hdmi_via_ir", "label": "Send the HDMI keys as infrared", "type": "boolean" }
],
"default_commands": [
  { "name": "HDMI 2", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2",
    "irKeyCode": "G:GoVideoO1 32 Bit:()(0xE0E07D82)():3", "irWhen": "hdmi_via_ir" }
]
```

The Hub keeps both fields through device saves, command saves and reloads (a save that sends a command back without them keeps the stored ones; `null` or `""` removes them) and copies them from the manifest when a device is created from `default_commands`, or when a preset command is added from `default_commands` or `optional_commands` (a new device never gets `optional_commands`). Firmware older than this feature ignores the two fields: the command then goes to the plugin, so a plugin should still handle it (or report it as unsupported).

#### Command sequences (`macroSteps`)
A `default_commands` or `optional_commands` entry with `"transport": "macro"` is a sequence of the plugin's own commands (docs/API.md 3.5 has the step fields). It has no `keyCode`:

```json
"default_commands": [
  { "name": "PortCheck" },
  { "name": "Home" },
  { "name": "WakeAndHome", "transport": "macro", "macroSteps": [
    { "type": "command", "command": "PortCheck", "stopOnError": true },
    { "type": "delay", "delay": 500 },
    { "type": "command", "command": "Home" }
  ] }
]
```

- 1 to 32 steps. A command step names an entry of `default_commands` that is not a sequence itself; leave `transport`, `plugin` and `commandId` out, the Hub fills them in. The install is refused otherwise.
- `"stopOnError": true` ends the sequence when the command cannot be sent to the plugin or the plugin replies `"ok": false` (see [the reply datagram](#optional-reply-datagram-to-harmony_hub_socket)) within 2 s. Without a reply in that time the sequence goes on, so a command made to guard the following steps must reply.
- On a device made from a template, a command name exists once: when the template has its own command (infrared, HTTP) with the name of one of yours, that one can take its place, and a step with that name sends it. `stopOnError` then waits for no reply.
- A `delay` is 1 to 120000 ms.
- Firmware older than this feature sends the entry to the plugin as a plain command: set `min_harmony_version`. Development builds made after v4.0.0 that have sequences but not this feature run the sequence without `stopOnError`.

---

### Pairing Protocol

`POST /api/plugins/pair` (`{"id", "action": "start" | "pin", "host", "pin", "port"}`, `port` optional) starts the plugin if needed, removes `/tmp/plugins/<id>.status`, and sends one datagram:

```json
{ "plugin_id": "android-tv", "hub_name": "Harmony Living", "command": "pair", "action": "start_pair", "host": "192.168.1.60" }
```

`action` is `finish_pair` with `pin` for the second step. The plugin answers by writing `/tmp/plugins/<id>.status` (write a temporary file, then `rename()` it: the Hub polls the file every 100 ms for up to 15 s and must not read half of it):

```json
{ "ok": true, "action": "start_pair", "stage": "pin_required", "message": "Enter the code shown on the TV", "paired": false, "host": "192.168.1.60" }
```

The route returns this object, with HTTP 400 when `ok` is false. Keep pairing keys in `HARMONY_PLUGIN_DATA`.

The datagram also carries `timeout_s`, the manifest's `pairing.timeout_s` (default 15, at most 60): how long the Hub waits.

#### Pairing without a host (`"type": "listen"`)
A plugin that finds its device itself (it hears the device's own radio packets, for example with `adv_listen` below) declares `"pairing": {"supported": true, "type": "listen", "requires_host": false, "timeout_s": 30}`. Then:

- `POST /api/plugins/pair {"id", "action": "start"}` needs no `host`. The datagram has no `host` either. The route waits at most 1 s for a first status and answers `{"ok": true, "stage": "listening", "timeout_s": 30}` when there is none, or `ok: false`, `stage: error` at once when the plugin is not running or its socket takes no datagram. A start or PIN step of a `pin_display` pairing waits 15 s at most, whatever `timeout_s` says. The status file is read up to 4,096 bytes: a longer one reads as `waiting`.
- `{"id", "action": "status"}` returns the current status file and sends nothing (`stage: waiting` while there is none). The UIs poll it every second.
- The plugin ends with `stage: done` (or `ok: false` and `stage: error`). A `config` object in the status holds what it learned: the UIs fill the device's config fields with it, and the user saves the device. Only keys the manifest's `config_fields` declare, with string, number or bool values, are returned.

```json
{ "ok": true, "action": "start_pair", "stage": "done", "message": "Switch 2 found", "config": { "switch_mac": "98:E2:55:99:1F:97", "controller_mac": "11:22:33:44:55:66" } }
```

#### Pairing confirmed on the device (`"type": "confirm"`)
For a device that asks the user to accept the Hub on its own screen (a Samsung or LG TV) and then gives the plugin a token: `"pairing": {"supported": true, "type": "confirm", "timeout_s": 45}`. It runs as `listen` above (the route answers within 1 s, here with `stage: confirm_on_device`, and the UIs poll `status`), but a `host` is needed (the device's `host` config field) and no PIN is asked. Keep the token the device gives in `HARMONY_PLUGIN_DATA`, not in the status `config`: `config` is for values the user may see and edit.

---

### Bluetooth Helpers (`BLEADV:`, `adv`, `bt_page`)

- **`BLEADV:<hex>`** keyCode: a command whose keyCode is `BLEADV:` and up to 31 bytes of legacy advertising data (AD structures, hex) is broadcast by `hub_btstack`; `hub_daemon` checks the payload and sends `adv <hex>` to it. No plugin process is involved.
- **`adv <hex> [ms] [addr=AA:BB:CC:DD:EE:FF]`**: a text datagram a plugin may send to `/tmp/hub_btstack.sock`. Non-connectable, 100 ms interval (the shortest Bluetooth 4.0 allows), for `ms` (200 to 10000, default 1200). Broadcasts run one after another (8 queued at most). With `addr=` the packet goes out from that address, set as the LE random address while it is on air, then the Hub's public address is back; meanwhile the BLE remote does not connect (it does once the broadcast ends).
- **`adv_listen <plugin_id> <seconds> [hex_filter]`**: a passive LE scan for `seconds` (1 to 60; `0` stops early). Each advertising report whose data contains `hex_filter` (at most 16 bytes, anywhere in the data; none: every report) is sent to `/tmp/plugins/<plugin_id>.sock`:
  ```json
  { "plugin_id": "switch2-wake", "command": "adv_report", "action": "tap", "value": 0, "addr": "AA:BB:CC:DD:EE:FF", "addr_type": 0, "event_type": 3, "rssi": -60, "data": "0201061BFF5305..." }
  ```
  Repeats are not filtered: the plugin drops what it saw already. The scan runs at 50 % (interval 60 ms, window 30 ms) and pauses while a Bluetooth host is paged. One plugin listens at a time; a listen is refused while a remote scan or pairing runs, and a remote scan or pairing started by the user ends a listen. Meanwhile the BLE remote reconnect waits; when the paired remote advertises (a key pressed), the listen ends so it can connect, and a new listen is refused until it is connected (15 s at most). If it is not ready once in those 15 s (it cannot connect: bond lost, or another device sends from its address), its advertising does not end the next listen, until that listen ends (60 s at most, renewals included) or the remote is ready: such a remote ends every second listen, not every one.
- **Older firmware** answers neither: it ignores `adv_listen`, and sends an `adv ... addr=` from the Hub's own address. With `addr=` the address must be six hex pairs with `:` (not all zero); a broadcast from another address waits while the BLE remote connects or a remote pairing window is open (plain broadcasts queued behind it go first), and is dropped after 10 s of waiting.
- **`bt_page <target_mac> [spoof_mac]`**: a text datagram a plugin may send to `/tmp/hub_btstack.sock`. `bt_page` pages the target (optionally from a spoofed BD_ADDR, restored afterwards) and disconnects at once. The spoof needs a controller whose address hub_btstack can change (CSR, as in the Hub, or Broadcom/Cypress/Infineon); on any other controller a page with a spoof address is dropped and logged. One page runs at a time; a page with no answer ends after 10 s.
- **`/tmp/hub_btstack.lock`**: a helper that needs the radio alone (the `ps5-wake` cold wake restarts the CSR8811) creates this file; while it exists the `init.sh` supervisor does not restart `hub_btstack`. Remove it when done. A lock older than 120 s is taken as stale and removed.

---

### Action Lifecycle & Debounce Rules

- **Tap (`tap`)**: Standard momentary press (e.g. WebUI click or short physical button tap). Dispatched once.
- **Press (`press`)**: Triggered when a physical remote button is first depressed.
- **Repeat / Hold (`repeat`)**: Triggered periodically while a physical remote button is held down.
- **Release (`release`)**: Triggered when the button is released.
- **Lost release**: a release can be lost. A plugin that holds a key down on its device (press without release) must release it by itself when no `repeat` or `release` came for about 600 ms, the deadline `hub_daemon` uses for held IR keys.
- **One-shot commands** (launch an app, type text): act on `tap` or `press` only, and ignore `repeat` and `release`, or a remote button runs them several times.
- **Hardware Debounce**: `hub_daemon` enforces an automatic 90 ms debounce window. Duplicate identical `tap` or `press` pulses sent within 90 ms are dropped to prevent erratic double-fires.

---

### Target Architecture & Cross-Compilation

The Harmony Hub CPU is an **Atheros AR9330 (MIPS 24Kc, big-endian)**. Harmony-NG runs on the **Linux 6.18** Hub system (`build/build_kernel6.sh`, `build/build_rootfs6.sh`), whose C library is the toolchain's shared **uClibc-ng 1.0.59** (64-bit `time_t`). The stock Linux 2.6.31 with uClibc 0.9.30 is no longer supported.

#### Cross-Compiler Toolchain
The MIPS Buildroot toolchain (`mips32--uclibc--stable-2026.08-1`, uClibc-ng 1.0.59 / GCC 15.3.0) is found by `build/compile_all.sh` in `build/toolchains/`; it is not downloaded. Get it from the Bootlin toolchain archives (`mips32--uclibc--stable-2026.08-1`).

```bash
# Add MIPS toolchain to PATH
export PATH="$(pwd)/build/toolchains/mips32--uclibc--stable-2026.08-1/bin:$PATH"

# Compile a dynamically linked executable against the Hub's uClibc-ng
mips-buildroot-linux-uclibc-gcc -Wall -Os -s -o my_daemon main.c -lm
```

#### Binary Guidelines
1. **Link dynamically** against the Hub's `libc.so.0` (uClibc-ng merges libpthread and libm into it), as the Hub's own binaries do: a static binary is much larger, and `/data` has about 5 MB for everything. The headers and the library on the Hub are the same uClibc-ng 1.0.59, so whatever links runs (`<ctype.h>` included).
2. **Threads**: the 6.18 kernel has futexes, so condition variables, semaphores and `pthread_join` block as they should. One thread with a `poll()` loop is still the smallest design.
3. **Prefer POSIX shell scripts** using BusyBox applets (`sed`, `awk`, `wget`, `nc`) when network protocols allow (such as HTTP REST APIs). A script entrypoint must also stay in the foreground (`exec` the last command).
4. **TLS: link the Hub's BearSSL**, do not bundle one (next section).

#### Using TLS: the shared BearSSL
The Hub firmware ships BearSSL once, as `/data/harmony/lib/libbearssl.so.0` (about 165 KB, needs
only `libc.so.0`). The firmware's own TLS client (`hub_fetch`, for updates and HTTPS devices) uses
it too. A plugin links it instead of a static copy of its own:

```bash
# BearSSL sources at the pinned commit (copied from build/vendor/bearssl, no download),
# then the firmware build makes payload/lib/libbearssl.so.0
sh build/fetch_bearssl.sh
sh build/compile_all.sh bearssl

mips-buildroot-linux-uclibc-gcc -Wall -Os -s -I build/tmp/bearssl/inc -o bin/my_daemon main.c \
    -L payload/lib -l:libbearssl.so.0
```

and lists it in the manifest: `"requires_libs": ["libbearssl.so.0"]`. The Hub starts every
plugin with `LD_LIBRARY_PATH=/data/harmony/lib`; a plugin binary started by hand needs the same
variable. The `android-tv` plugin linked this way is 34 KB instead of 100 KB.

- **The commit is part of the ABI.** BearSSL contexts (`br_ssl_client_context`, ...) are structs
  the caller allocates, so their size and layout must match the library. The library is built
  from the commit pinned in `build/fetch_bearssl.sh`: compile against the headers of that commit.
  A new commit gets a new name (`libbearssl.so.1`), and the old one stays until the plugins that
  need it are rebuilt.
- **Certificates.** The Hub's CA bundle is `/data/harmony/cacert.pem` (PEM; strip CR before
  feeding it to `br_pem_decoder`, a copy from a Windows checkout has CRLF line ends). A device on
  the LAN with a self-signed certificate is better served by pinning its key on first use, as
  the `android-tv` plugin does.
- The library exports only the functions in `build/bearssl_exports.txt`: the TLS 1.2 client,
  certificate and PEM decoding, hashes, HMAC, HKDF, HMAC-DRBG, RSA and EC keys and signatures,
  raw AES/GCM/ChaCha20. A plugin that needs more asks for it in that list (a new name keeps the
  SONAME; removing one needs a new SONAME).

---

### Packaging & Testing

1. Create a clean staging directory with `manifest.json` and your binaries:
   ```bash
   mkdir -p /tmp/pkg_staging/bin
   cp manifest.json /tmp/pkg_staging/
   cp my_daemon /tmp/pkg_staging/bin/ && chmod +x /tmp/pkg_staging/bin/my_daemon
   tar -czf my-plugin.tar.gz -C /tmp/pkg_staging manifest.json bin
   ```

2. Test installation locally on the Hub:
   ```bash
   # Upload and test via API (authentication must be on: pass an admin token).
   # The upload is base64 inside JSON only, at most 1 MB of archive.
   base64 my-plugin.tar.gz | tr -d '\n' > /tmp/pkg.b64
   curl -X POST http://<hub-ip>:8089/api/plugins/install \
        -H "Authorization: Bearer <admin token>" \
        -H "Content-Type: application/json" \
        -d "{\"archive_base64\":\"$(cat /tmp/pkg.b64)\",\"dev\":true}"
   ```
   Pass `"sha256": "<64 hex>"` instead of `"dev": true` to have the Hub check the archive.

3. Run the firmware's plugin tests (`tests/suite.d/27-plugins.sh`: `test_plugin_mgr` and `test_plugin_device_save.py`).

---

### Publishing & Distribution

There are two ways to publish your plugin:

#### Option A: Submit a PR to Official `harmony-ng-plugins` (Recommended)
To make your plugin visible to all Harmony-NG users out-of-the-box:
1. Fork [**https://github.com/Harmony-NG/harmony-ng-plugins**](https://github.com/Harmony-NG/harmony-ng-plugins).
2. Add your plugin folder `<plugin_id>/` at the repository root (a copy of [`template/`](#start-from-the-template)), its build to `build_plugins.sh` and its test to `scripts/run_host_tests.sh`. Commit the binaries that `./build_plugins.sh` made: CI fails when they differ from its own build.
3. Open a Pull Request: CI builds it for the Hub and runs the host tests. Once merged, the release workflow publishes `<plugin_id>-v<version>` and adds the plugin, with its SHA-256, to `repository.json`. Bump `version` in `manifest.json` to release a change.

#### Checksums and URLs
Downloads use `hub_fetch`, which checks the server certificate against the Hub's CA bundle (BusyBox `wget`, which checks none, only when `hub_fetch` or the bundle is missing). Every install that is not marked `dev` needs a SHA-256: the request's `sha256`, or the `sha256` of the marketplace entry for that `download_url`. Without one the install is refused, and an archive whose SHA-256 differs is refused. A `sha256` sent with a `dev` URL install is refused (the raw files cannot be checked). `build_plugins.sh` in `harmony-ng-plugins` writes `repository.json` with the checksum of each archive it builds: upload those exact archives. A pull installs the current marketplace entry of the plugin's id (checked the same way), from the repository it was installed from (two repositories may list the same id), or a dev plugin again from its dev URL. A plugin whose repository is not known (uploaded, or installed by an older version whose archive no catalog lists now) cannot be pulled: install it again from the marketplace.

URLs (repositories, downloads) must be `http://` or `https://` with plain characters only (letters, digits, `-._~:/?#@&+,=%`). File names in a manifest's `files` list must be relative paths of letters, digits, `.`, `_`, `-` and `/`, without `..`. An archive with an absolute path, a `..` entry, or a symbolic or hard link entry is refused.

#### Option B: Host Your Own Community Repository
To distribute your plugin independently, host a `repository.json` index on GitHub or any HTTP server:

```json
{
  "repo_name": "My Community Plugins",
  "repo_version": "1.0.0",
  "plugins": [
    {
      "id": "my-plugin",
      "name": "My Custom Driver",
      "version": "1.0.0",
      "author": "Your Name",
      "description": "Integration driver for my smart device",
      "homepage": "https://github.com/username/my-plugin",
      "download_url": "https://github.com/username/my-plugin/releases/download/v1.0.0/my-plugin.tar.gz",
      "sha256": "<64 hex characters: SHA-256 of the archive at download_url>",
      "unpacked_bytes": 58858,
      "device_definition": {
        "device_type": "my_device",
        "display_name": "My Device",
        "config_fields": [
          { "key": "host", "label": "Device IP", "type": "string" }
        ],
        "default_commands": [
          { "name": "PowerToggle", "keyCode": "PLUGIN:my-plugin:PowerToggle" }
        ]
      }
    }
  ]
}
```

Users paste your repository URL into the **Repositories** tab (web app: **Settings**, **Plugins**) and then install your plugin from the **Marketplace** tab.

**Unpacked size** *(optional)*: `unpacked_bytes` (a non-negative integer, in bytes) is the total
size of the files in the archive at `download_url`, the figure the Hub adds up from `tar -tvzf`
before an install. The official repository does not write it yet. The Hub does not use the value
for its own checks; its marketplace rows carry it, for a client that wants to warn before a
download. The Hub passes the repository's value through without checking its type; a client
treats a value that is not a non-negative integer as unknown.

To install, the Hub needs the unpacked size plus 256 KiB free on the plugin partition, and plus
2 MiB free in `/tmp`, where the downloaded archive is at the same time. The `storage` object of
`GET /api/plugins` covers the first check only. The second depends on free RAM on a Hub whose
`/tmp` is a ramfs (`MemFree` plus half of `Cached`), which no route returns, so a client can say
that a plugin does not fit on the partition, but not that an install will succeed.

The value describes one exact archive: give each release block in `next` its own, never one copied
from another release. A `next` release that stands in brings its own value to the row, or none
when its block has none. Older firmware (`v3.1.2` and `v4.0.0` beta-3 among them) keeps the top
level's value next to the stand-in's `version` and `download_url`, and no field in `/api/status`
tells those builds apart from a newer build. Without a capability for this, a client whose row has
a different `version` than the entry's top level reads the size from the matching release block of
`repository.json` or treats the row's value as unknown, on every Hub.

**Releases for a newer Harmony-NG**: the top level of an entry is the release every Hub can run
(Hubs on 3.0.0 and older read nothing else). A release that raises `min_harmony_version` goes
into `next`, a release block or a list of them:

```json
"version": "1.2.0",
"download_url": "https://github.com/username/my-plugin/releases/download/v1.2.0/my-plugin.tar.gz",
"sha256": "<64 hex characters>",
"next": [
  {
    "version": "1.3.0",
    "min_harmony_version": "4.0.0",
    "download_url": "https://github.com/username/my-plugin/releases/download/v1.3.0/my-plugin.tar.gz",
    "sha256": "<64 hex characters>",
    "unpacked_bytes": 61440
  }
]
```

A Hub takes the newest `next` release whose `min_harmony_version` it meets in place of the entry
(its `version`, `download_url`, `sha256`, minimum, `platform` and `unpacked_bytes`) for the
marketplace, installs and pulls by
id, when it is newer than the top level, or when the Hub cannot run the top level (its own
`min_harmony_version` is higher than the Hub's version): then even an older `next` release
stands in. Any other Hub keeps the top level. `gen_repository.py`
in `harmony-ng-plugins` keeps the last release without the new minimum at the top level and
writes the newer ones into `next`. Both UIs offer an update only for a newer release, never for
an older one than the installed plugin.

The marketplace lists an entry whose platform, after that, this box cannot run only when it is
built for the same kind of box: a Hub lists a `v4-time64` entry as not installable, but leaves out
a `linux-*` one, and a Linux box leaves out a `v4` one. A plugin with no Hub build (hdmi-cec) has
its first platform's release at the top level, with a `min_harmony_version` of at least 4.0.0 so
that older Hubs refuse it, and its other platforms in `next`.

---

### Security

- A plugin runs as root. Installing one runs its code as root, so the install, pull and repository routes need authentication to be on and the admin role.
- **IPv6 (`"needs": ["ipv6"]`)**: the Hub gets a global IPv6 address, with no NAT in front of it, and its kernel has no firewall (no netfilter). Whatever the plugin listens on with `[::]` can then be reached from the internet wherever the router does not filter IPv6, and so can any other installed plugin's `[::]` listener (or one opened with `getaddrinfo(NULL, ...)`, `AF_UNSPEC` and `AI_PASSIVE`), also a plugin that does not need IPv6. Listen on IPv6 only for what needs it, protect it (Matter's PASE and CASE sessions are encrypted and authenticated), and say in the plugin's documentation what it opens.
- **What the authentication gate does not stop**: while authentication is off, any client on the LAN can turn it on with an account of its own (`POST /api/system-action`, action `auth`), sign in and install a plugin. The gate makes that visible (the owner is locked out of the Hub afterwards), it does not prevent it. Turn authentication on yourself before the Hub is on a network you do not control. Real protection against an untrusted LAN needs signed catalogs and archives (roadmap task 1.3).
- **What the SHA-256 protects against, and what not**: the checksum catches a damaged or cut download. For the official `Harmony-NG/harmony-ng-plugins` repository, the Hub also fetches `repository.json.sig` and verifies its Ed25519 signature against the firmware's release keys (`ota_verify_signature()`). A catalog whose signature is missing or wrong is refused, and the last verified one since the Hub started stays. The repository's former URL (`iranl/harmony-ng-plugins`) is read as this one: it needs the signature too, and the repository list shows only the new URL. Community repositories without a signature are still accepted (`"verified": false`); add only community repositories you trust.

---

## Reference Plugins

The plugins the marketplace offers are in the **harmony-ng-plugins** repository, with a `template/` to start from:
👉 [**https://github.com/Harmony-NG/harmony-ng-plugins**](https://github.com/Harmony-NG/harmony-ng-plugins)

Two to read first: **`roku-ecp`**, the smallest one (plain HTTP to a Roku), and **`android-tv`**, which pairs (`pin_display`) and talks TLS with the shared BearSSL. The repository's README lists the others (TVs, consoles, Wake-on-LAN, ...).
