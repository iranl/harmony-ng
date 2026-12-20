# Harmony-NG roadmap

Version 0.132 (2026-12-20). Status: proposal for review. It collects the
work in progress on branches and the open design questions into phases with tasks, priorities
and a status for each task.

The order of the phases is a proposal, not a promise. The maintainers decide what goes into
which release.

## How to read it

- **Phase:** a group of tasks with one goal and an exit test. Phases overlap in time; the number
  is the order in which they unblock each other (see "Dependencies").
- **Task id:** `<phase>.<n>`, stable. The matching item on the project board carries it in its
  title (see "Tracking").
- **Priority:** P0 = needed before the next stable release; P1 = planned, next in line; P2 =
  wanted, not scheduled.
- **Size:** S = a day or less, M = a few days, L = a week or more, for one person who knows the
  code.
- **Status:** open, in progress (with the branch or PR), done (with the PR or commit).

## Where the project stands

Released: v2.4.0, v2.4.1 and v2.4.2 (2026-11-13 and 14). They came after a review of the whole
codebase; six security advisories were fixed and published with them.

In `main` since v2.4.2 (about 50 pull requests), among others:

- remote keys reach the device without the added delays (#207), a held infrared key repeats
  until its release (#208), lost key frames are counted (#209), a key pressed with the screen
  off is sent before the screen lights up (#210);
- no futex-based waits on the Hub, whose kernel has none (#211); config writes and update
  installs that survive a power cut (#191, #197, #198); request body limits (#202);
- documentation and OpenAPI checked against the code (#229); firmware tests in four parallel CI
  groups (#231);
- the recovery access point removed (#234) and replaced by the stock way: the Wi-Fi set over USB
  from a computer (#236);
- every web interface text behind translation keys, six languages (#235);
- one copy of the SSH server on the Hub instead of two (#239).

Merged after 0.2 of this document (up to v3.0.0): the plugin system, marketplace and reference
plugins (#243, #253, plugins in `Harmony-NG/harmony-ng-plugins`); HTTP(S) and TCP devices with
verified HTTPS downloads (#252); stock remote behaviour, hidden devices and six remote slots
(#251, #263); the Hub-driven switch screen and Help key (#248); flash and RAM reclaimed: stock
resources that can be emptied, a 304 KB SSH server, packed stock icons, smaller binaries (#246,
#254, #255, #258, #264); Bluetooth radio re-attached by the supervisor (#265); infrared fixes:
Sky 28 Bit, stock stream polarity, START played once (#279, #282, #283); and the follow-ups of
their reviews (#271-#278, #284).

Released since: v3.1.0, v3.1.1 and v3.1.2 (2026-11-28), and v4.0.0 as a pre-release
(2026-12-01). Merged since v3.0.0, among others:

- Linux 6.18 on the Hub, the base of v4.0.0 (#308, #309, #310, with #332, #335, #344, #345,
  #357, #363, #390, #393, #396); Linux 6.18 for the screen remotes, experimental, installed by
  hand (#365);
- devices: Combined devices with a transport per command, device templates, unique command ids
  and several plugins per device (#298, #299, #395);
- updates: bundle-only releases, a beta channel, development and pull request builds over the
  air (#305, #312, #329, #405); the 3.1.2 hotfix and a room check before anything is written
  (#322, #323, #324);
- Home Assistant: the formats of the bridge (#380); the update state for the integration (#326,
  #328, #402); the integration is WebSocket only (#399);
- remotes: the activity sleep timer (#346), number pad (#318, #330), gestures (#355), key layers
  (#285), Clean Wake (#300), icons on on-screen buttons (#302), vibration (#303);
- Bluetooth: PIN entry and the PS3 remote profile (#297), HID pages per host (#349);
- infrared: all 631 archive protocols (#371), one stock press from every route (#288, #353);
- logging levels (#343), ZRAM in the web UI (#340), clearing a remote map (#342).

Released: v4.0.0 (2026-12-18), the first stable release on Linux 6.18, with about 320 pull
requests merged since v3.1.2, among others:

- the new app served at `/` by default, the legacy web UI kept at `/index.html` (#700);
- the `key` action and hold queue, command classes, long and double press (#497);
- device state and its reports (#424, #436, #489), device inputs (#549), power one device
  (#556), the activity keys and favorites API (#588);
- Home Assistant devices on the Hub and the `ha` transport (#423, #553);
- the one-command Hub install and the graphical installer (#712, #718, #755, #773, #784);
- the remote simulator (#730) and the local MCP server (#577).

Released: v4.0.1 (2026-12-19), the first update of v4, among others:

- Home Assistant devices on the Hub, the bridge announced as `ha_bridge` (#633);
- up to 24 activities on the Hub and the remotes (#746);
- BLE remotes: one press per key, holds for remotes that send no repeats (#762);
- the Linux 6.18 switch shown for a remote slot that needs it (#749);
- Bluetooth controllers other than CSR, the firmware on other hardware (#788, #789, #790);
- Hubs on 3.1.x told that v4 is out and installs with the release bundle (#801).

## Phases at a glance

| Phase | Goal | Priority | Needs |
|---|---|---|---|
| 0. Foundation | A release people can trust: reviewed, documented, tested | P0 | none |
| 1. Plugins and network devices | Devices beyond IR and Bluetooth, added without touching the core | P0 | none |
| 2. Keys, holds and touch | Every key behaves the same from every source; the touch remotes get long press, gestures, number pad and device screens | P1 | none |
| 3. Activity engine | Activities start and stop as a state machine that knows what happened | P1 | 1 (reply channel), 2 (command classes) |
| 4. Home Assistant, both ways | State from Home Assistant drives the engine; the Hub and remotes control Home Assistant devices | P1 | 3 |
| 5. One app | One designed app for web, Android, iOS and desktop (the native shells in their own repositories) | P1 | none to start; 3 for state and repair screens |
| 6. Setup and operations | Easier first install, safer updates, more code sources | P2 | none |

## Phase 0. Foundation

Goal: the next stable release is reviewed, documented and tested. Exit test: every P0 task below
is done and a release candidate ran for a week on at least two setups without a regression.

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 0.1 | Whole-codebase review (safety of Hub and remote, deploy tools, HTTP and auth, updates, concurrency, RF, Bluetooth, orchestrator, UIs, tools) | P0 | L | done (six advisories, v2.4.1, v2.4.2) |
| 0.2 | Fix the review findings: every critical and high one, the medium and low ones in batches, the design questions decided | P0 | L | done (#111-#187, #189-#204, #211-#219; decisions in #220, carried out in #222-#228, #233-#235) |
| 0.3 | Documentation pass: every document checked against the code | P0 | M | done (#229); about 25 small points left, most on lines later PRs changed |
| 0.4 | OpenAPI pass: every route and event present and correct; the file is parsed and compared with the routes in CI | P0 | M | done (#229) |
| 0.5 | Test coverage map: list features without a test, add tests for the P0 ones | P0 | M | in progress (tests added with every fix; no map yet) |
| 0.6 | Build with current compilers | P0 | S | done (#111) |
| 0.7 | Sanitizer and static-analysis jobs in CI (address and undefined-behaviour sanitizers on the host tests, one analyser) | P1 | M | open |
| 0.8 | Hardware test checklist per release (Hub, Elite or Ultimate, a screenless remote, one IR and one Bluetooth device) with a results template | P0 | S | open |
| 0.9 | Elite screen turns off and on again at the first display timeout, off for good only after two timeouts (seen on 2.2.1) | P0 | S | done (#251) |
| 0.10 | README and remote documentation screenshots from the current Elite interface | P1 | S | done (#248) |
| 0.11 | Remote power soak: a week of normal use with the flight recorder on, results in `REMOTE_BATTERY_OPTIMIZATION.md` | P1 | M | open (flight recorder in #109) |
| 0.12 | Release notes and upgrade notes written per release from the merged PRs | P1 | S | open |
| 0.13 | CI split into firmware tests (four parallel groups) and host tool tests, one Python version | P1 | S | done (#230, #231); six firmware test groups dealt by time, docs-only pushes to main and stale pull request runs cancelled, #804 merged |

## Phase 1. Plugins and network devices

Goal: a device that is controlled over the network (or any other way) is a plugin, installed from
the app, usable in activities and on any key. Exit test: an Android TV and a Roku are added from
the marketplace and run in an activity with power on, input and navigation.

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 1.1 | Plugin manager, marketplace, plugin devices in the device editor, documentation | P0 | L | done (#243, #253); extended by #292, #293; on-demand plugins #411 open; optional commands in the manifest #422 merged; updates staged with little free space #561 merged, not yet tested on hardware; versioned corrections of plugin device settings #563 open; optional `kind` in the manifest and `unpacked_bytes` in the repository index #570 merged; a storage fit hint in the new app's marketplace #601 merged; device sequences declared in the manifest (`macroSteps`) and `stopOnError` on macro steps #609 merged; a marketplace update bound to one release, with ambiguous sources refused, #562 merged; an update whose program cannot start fails and the previous version is started again #564 merged |
| 1.2 | Reference plugins: Roku (ECP), PlayStation wake, Android TV | P0 | M | done (#243; plugins in `Harmony-NG/harmony-ng-plugins`) |
| 1.3 | Plugin packages verified before install (checksum from the repository index; signature for the official repository) and installed with a flash-space check | P0 | M | done (#243, #253: SHA-256 required for every install except dev, free-space check, swap only when complete; the signed `repository.json` of the official repository checked on the Hub #489, signed by `release.yml` of `Harmony-NG/harmony-ng-plugins`) |
| 1.4 | Optional reply datagram: a plugin can confirm or refuse a command (request id, ok, reason) | P1 | S | done (#489: reply datagrams on `HARMONY_HUB_SOCKET`, `"wait"` on `/api/ir-send`, the capability `plugin_reply`) |
| 1.5 | Optional state datagram: a plugin reports power, input and availability of its device | P1 | S | done (#489: state datagrams reported as device state with the `plugin` source, the capability `plugin_state`) |
| 1.6 | Android TV plugin on the Android TV Remote protocol: pairing code, discrete power, every key, app launch, power state | P1 | L | done (`android-tv` in `Harmony-NG/harmony-ng-plugins`) |
| 1.7 | Wake-on-LAN as a command any plugin device can use for power on | P1 | S | done (`wol` in `Harmony-NG/harmony-ng-plugins`) |
| 1.8 | Plugin for devices with a simple HTTP or TCP API described in the manifest (no code needed) | P2 | M | done (HTTP(S) and TCP devices #252; Combined devices and templates in 1.11) |
| 1.9 | BLE broadcast commands | P1 | M | done (BLE `adv` commands for plugins, #243, #253; #43 closed) |
| 1.10 | Plugin author kit: template, cross-build recipe, test harness that plays the Hub side | P2 | M | open (`template` in `Harmony-NG/harmony-ng-plugins`; cross-build recipe and test harness open) |
| 1.11 | Device model: Combined devices with a transport per command, device templates, unique command ids and several plugins on one device | P1 | M | done (#298, #299, #395); #395 not yet tested on hardware |

## Phase 2. Keys, holds and touch

Goal: press, hold and release mean the same thing from every input (RF remote, Bluetooth remote,
web, Android, API, MQTT) to every output (IR, Bluetooth, plugin, MQTT), and the touch remotes
offer what the stock firmware offered. Exit test: on an Elite, a key with a short and a long
action, a swipe, the number pad and a device screen all work and are editable in the app; a held
toggle fires once from every input.

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 2.1 | Input model note (`docs/INPUT_MODEL.md`): press, tap, hold, release, long press and double press across remotes, touchscreen buttons, gestures, BLE, API, WebSocket and MQTT | P1 | S | done (`docs/INPUT_MODEL.md`, #497) |
| 2.2 | Hub `key` action and hold queue: hold cadence, release timing and multi-protocol dispatch across IR, BT, Plugin, HTTP/TCP, MQTT and device macros | P1 | M | done (key path #207, held IR keys #208, key loss counter #209, wake key #210, stock press on every route #288, #353, held sequence steps #301; the `key` action, hold queue and device macros across every transport #497); not yet tested on hardware; held IR frames sent without gaps between them #544 merged; a held IR key that steps once per hold on devices that opt in (`repeatPerHold`) #606 merged; a Bluetooth command's key-name code sent, and saved Bluetooth scripts run by the Hub from keys and activities, #689 merged, not yet tested on hardware; one press per key from a BLE remote, with holds from a timer for remotes that send no repeats, #762 merged; a command held on the remote's device pages repeated over RF with press, hold and release, and a hold indicator on the remote's screen, #823 open |
| 2.3 | Command classes (`auto`, `repeatable`, `fire_once`): protocol defaults and per-command overrides across Hub and editors | P1 | M | done (#497: `auto`, `repeatable` and `fire_once` with protocol defaults, overrides in the legacy and new app editors); not yet tested on hardware; `repeatable` honoured for HTTP, TCP and macro commands that set it #820 open; a command's hold behaviour in the new app's editors, with timing presets and a test pad, #819 open |
| 2.4 | Multi-command and repeated requests over MQTT and WebSocket | P1 | S | done (#110) |
| 2.5 | Long press: a second action per hard key, gesture, and on-screen/favorite button (`longPress`, RF screen-button `PRESS`/`HOLD`/`RELEASE`, `key_disambig.h`, editors) | P1 | L | done (#497: Hub, RF, Bluetooth remotes, legacy and new app editors); not yet tested on hardware |
| 2.6 | Gestures on the touch remotes: swipe up, down, left, right and tap on a gesture screen, each mapped like a key | P1 | L | done (#355); not yet tested on hardware |
| 2.7 | Number pad screen on the touch remotes, per activity | P1 | M | done (#318) |
| 2.8 | Device screens on the touch remotes: per-device page with chosen on-screen buttons and the hard keys mapped to that device, built automatically and editable | P1 | M | done (pages built from the device commands, on-screen buttons per device edited in the web UI and used by the Hub and the remote since #392); not yet tested on hardware |
| 2.9 | Stock migration keeps long-press, double-press, gesture and number-pad entries of the stock maps | P1 | M | done (number pad #330; gestures #355; long and double presses on keys and gestures #497) |
| 2.10 | Double press as a third action per key (`doublePress`, zero-latency fast path when unbound) | P2 | M | done (#497, no added delay on keys without a long or double press); not yet tested on hardware |
| 2.11 | Favourite channels on the touch remotes | P2 | M | done (Favorites page per activity with its editor, #421) |
| 2.12 | Screenless remotes (Companion, Smart Control): long & double press on the activity keys (`WatchTVActivity`, `MovieActivity`, `MusicActivity`, `PowerOffActivity`), same editor as the touch remotes | P2 | M | done (unpair of screenless remotes #263; long and double press on the activity keys #497); not yet tested on hardware |
| 2.13 | Acknowledged key delivery over RF (`RF_CAP_KEY_ACK`, `RF_SET_KEY_ACK_ENABLED`, `RF_FLAG_ACK_REQ` + 1 retry and retry dedup) | P2 | M | done (#497: opt-in acknowledgement with one retry and retry dedup, set in the legacy and new app); not yet tested on hardware |
| 2.14 | Key layers: a set of key bindings per remote slot that comes before the running activity's own while it is on, turned on and off by a key or over the API (map format, RF key handling, API, and legacy/Svelte editors) | P2 | M | done (#285; editors in the legacy and new app #497); key layers for a Bluetooth remote, on the Hub and the new app's Bluetooth remote page, #771 merged |

## Phase 3. Activity engine

Goal: an activity start or stop is a state machine: one step at a time, each step sent, confirmed
or verified, a failure handled instead of ignored. Today the sequences rely on fixed delays (for
example the wait after a TV powers on before it takes an input command). Exit test: with a TV
that has a state source, an activity started twice in a row sends the power command once; a
device switched off by hand is switched on again; a failed step is shown with a repair.
Design: `docs/ACTIVITY_FSM_DESIGN.md` (proposal, open to revision).

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 3.1 | Agree the design: step contract, device state model, configuration fields, capability flag (a design proposal can be submitted as a separate PR) | P1 | S | done (agreed in discussion #452; `docs/ACTIVITY_FSM_DESIGN.md` 0.8 with the agreed changes, #453) |
| 3.2 | The machine in the orchestrator, one step at a time, old configurations unchanged | P1 | L | open |
| 3.3 | Bluetooth acknowledgements: request ids, replies and pushed link events from `hub_btstack` | P1 | M | done (request ids, replies and pushed link events, the capability `bt_ack` and `"wait"` on `/api/ir-send`, #466); not yet tested on hardware |
| 3.4 | Device state module with the sources Bluetooth link and network probe | P1 | M | done (formats in `docs/API.md` section 13, #420; the module with both sources, `GET /api/device-state`, #424); not yet tested on hardware |
| 3.5 | Reported state: one report format for outside reporters, with its rules (never invented, stale after silence, RAM only, rate limited) | P1 | M | done (report format and rules in `docs/API.md` section 13, #420; reports of the `ha` source and the capability `device_state_reports` #436; reports of the `plugin` source #489); #436 not yet tested on hardware |
| 3.6 | Verified steps and skipping: wait for a state instead of a delay; leave out a power or input command that is already satisfied | P1 | M | open |
| 3.7 | `device_command` and `device_state` events on WebSocket and MQTT: `device_command` covers every command the Hub sends, whatever started it (remote key, web UI, `/api/ir-send`, MQTT, activity step), and names that source; the `button` event stays for physical keys | P1 | S | in progress (`device_state` event on WebSocket and MQTT, #424 merged, not yet tested on hardware; `device_command` formats in `docs/API.md` section 14, #453 merged; its code open) |
| 3.8 | Repair: list of single fixes for the running activity with state hints, "resend what is needed" | P1 | M | open (today's Help resends the whole start sequence, #30; single fixes with state hints open) |
| 3.9 | Step state on the remote's start screen and repair list on its Help screen | P2 | M | open |
| 3.10 | Editors: completion rule and failure rule per step, state source per device, preview with criteria | P1 | M | open |
| 3.11 | Migration helper: propose verified waits where a device has a state source | P2 | S | open |
| 3.12 | Co-simulation devices that acknowledge and expose state, so the machine is tested end to end | P1 | M | open |
| 3.13 | Power one device: a route such as `POST /api/device-power` (`device`, `power` on or off) that runs the Hub's own power steps for one device outside an activity (the power sequence or its fallback, the step's transport or plugin, the Bluetooth disconnect after power off, the waits), so clients such as the integration's power switch (4.7) need not replay them; shares the one-device step builder with 3.8 | P2 | M | done (`POST /api/device-power` with the WebSocket and MQTT action `device_power`, #556); not yet tested on hardware |
| 3.14 | Device inputs: a list per device of input names and the command that selects each, filled by the stock migration (`InputFeature.Inputs[]`) and edited in the device editors; a reported `input` must be one of the names (another name is dropped: the entry is taken with `input` null and the answer lists it in `inputs_dropped`, #549); used by verified input steps, the skip rule and the integration's input select (4.7) (design 5, agreed in #452) | P1 | M | done (the list with its checks on every write, the read APIs, the stock migration, the legacy editor and the check of a reported `input`, #549; the new app's editor #648); #549 not yet tested on hardware; at an activity start, the input picked from a device's source menu or with a key that steps through the inputs, #735 open |

## Phase 4. Home Assistant, both ways

Goal: Home Assistant is a state source for the engine and a target for the Hub and the remotes.
Exit test: a light and a media player from Home Assistant are on an Elite key and in an activity;
the state of an infrared TV known to Home Assistant drives the activity's power step.

Today the Hub is controlled from Home Assistant three ways (`HOME_ASSISTANT.md`): the
`ha-harmony-ng` custom integration over the WebSocket (WebSocket only since its 0.1.13), MQTT
with discovery, and the Logitech-compatible mode for the built-in Harmony integration. Control in
the other direction is being built: the message formats are `docs/API.md` section 12 (#380), the
plan and the split of the work are in discussion #351. Step 1 is 4.4 and 4.5, step 2 is 4.6 and
4.10, step 3 is 4.1 after 3.5. Task 3.5 stays with the activity engine work (phase 3).

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 4.1 | The integration reports chosen entities as device state (needs 3.5) | P1 | M | in progress (alexdelprete, step 3 of #351: reports of exported entities and of Hub devices with the `ha` source, ha-harmony-ng #89 merged, ships in integration release 0.1.17; the Hub side, #436 of 3.5, merged) |
| 4.2 | The integration exposes `device_command` as events, so any key or step can start an automation (needs 3.7) | P1 | S | open |
| 4.3 | Design: Home Assistant devices as Hub devices. Commands travel as events on the connection the integration already holds, with a reply; no token on the Hub | P1 | S | done (#380: `API.md` section 12; discussion #351) |
| 4.4 | Hub device type for Home Assistant devices: commands, power and inputs supplied by the integration, command sets that only grow | P1 | L | in progress (aurelmarius, step 1 of #351: bridge and catalog, Home Assistant devices on the Hub and device limit 32 to 96 #423 merged, not yet tested on hardware; the `ha` transport (12.4) taken over by alexdelprete while aurelmarius's account is unreachable, discussion #461, #553 merged, not yet tested on hardware; aurelmarius's own PR for it, #450, closed without merge (#553 takes two pieces of it, #634 merged the other two: a press refused with 503 not counted for the duplicate filter, `test_ha_command` under the sanitizers); the capability `ha_bridge` announced (agreed in #461), #633 merged, its legacy web UI dropped for the new app; a save that keeps a select option the current catalog does not offer, the option still checked at each press, #859 open; the new app's screens for Home Assistant devices: the value editor of 12.4 for sliders and selects in every editor that binds a command #799 open, the bridge card open) |
| 4.5 | Integration side: pick devices or single entities, command profiles per kind of entity (lights, switches, covers, fans, scenes, scripts, media players), state back | P1 | L | in progress (alexdelprete, in the integration's repository: export options, catalog builder and `ha_command` handler merged, ha-harmony-ng #84; state back of exported entities ha-harmony-ng #89 merged, in integration release 0.1.17; names the user set, an "Actions" device per area and a preview before an export is sent, ha-harmony-ng #97 merged, the refused-export repair cleared when it no longer applies, ha-harmony-ng #99 merged, both in integration release 1.0.0; picking a whole Home Assistant device open) |
| 4.6 | Home control keys of the Elite (the four keys and the rocker) mapped to Home Assistant devices, with their state on the remote's screen | P1 | M | in progress (#17); step 2 of #351 (aurelmarius): RF protocol docs first, remote device limit 16 to 32 (#421 merged), a capability bit; the keys mapped to Home Assistant devices with their state on the screen open |
| 4.7 | Integration: Hub devices mirrored into Home Assistant per device. Child device with a `remote` entity and command buttons, opt-in; power switch and input select per device with state (needs 3.5) | P2 | M | in progress (child device with a `remote` entity, ha-harmony-ng #8; command buttons, disabled by default, ha-harmony-ng #16; power switch and input select with the Hub's device state, ha-harmony-ng #88 merged, ships in integration release 0.1.17) |
| 4.8 | Integration follows the Hub without reloads: new and removed remotes, hosts and devices | P1 | M | done (in the integration's repository: ha-harmony-ng #43, #46, #86, in integration release 0.1.17; the Hub's devices fetched again after an export even when another event follows at once, ha-harmony-ng #102 merged, in integration release 1.0.1) |
| 4.9 | MQTT command roles (which account may send which command) and MQTT over TLS | P2 | M | open (deferred in #220) |
| 4.10 | Home Assistant UI Control Primitives: the controls the remote's touchscreen needs for Home Assistant entities (momentary button, toggle, segmented action with optional PIN, slider or stepper, option list, text input and checklist, date and time picker; optional colour picker and D-pad mapping), with the entity domains each one serves (design in the board item; builds on 4.4 to 4.6) | P2 | L | open; step 2 of #351 (aurelmarius) |
| 4.11 | Activity keys and favorites API: a client acts as a remote slot in the running activity, with the key lookup hub_rf uses for that slot's remote (the layer that is on, the activity's binding, the number pad device, the `"-1"` and `"default"` entries); the activity's favorites run by label; the keys bound now; machine-readable reasons (`unbound`, `no_activity`, `no_map`) and capability flags; for the integration's media player (4.12) | P1 | M | done (alexdelprete: `POST /api/activity-key`, `GET /api/activity-keys`, `GET /api/favorites`, `POST /api/favorite` and the WebSocket and MQTT actions, #588); not yet tested on hardware |
| 4.12 | Integration: one media player per Hub on 4.11 (volume, mute, transport keys, channel numbers, next and previous channel, favorites by name), so Alexa, Google Assistant and the media cards control the running activity as the remote does; in the integration's repository (needs 4.11) | P1 | M | open |

## Phase 5. One app

Goal: one designed app for the browser, Android, iOS and desktop, replacing the two web
interfaces. Decided in discussion #314: a new app in Svelte 5; Tauri 2 as the shell for the
desktop and the phones (Capacitor is dropped); everything that talks to devices outside the web
page in one Rust library, which the desktop app includes, so it needs no external scripts or
tools. Design: `docs/UI_DESIGN.md` (starting draft, open to revision). `frontend/` gets no more
changes. Exit test: every function of the legacy interface is reachable in the new app within
three taps from one of four tabs, in six languages, and the legacy interface and `frontend/` are
removed.

Where the parts live (decided in discussion #314, two official app projects with their own
maintainers):

- **This repository:** the firmware, the web app `app/ui` (served by the Hub), the Rust library
  `hng-core` (`app/core`) and the command line `hng` (`app/cli`). Official apps that root, flash,
  back up or restore a device do it through `hng-core`.
- **`Harmony-NG/harmony-ng-tauri`** (to be created): the Tauri shell for Android, Windows, Linux
  and macOS. It builds on tagged versions of `app/ui` and `hng-core`, so a screen or a fix shared
  with the web app lands in this repository first and reaches the shell with the next tag. Tasks
  5.11, 5.12, 5.13, 5.16 and 5.19 move there; they stay in the table below with their ids. Those
  tags are task 5.20.
- **`Harmony-NG/harmony-ng-apps`:** the apps for Apple devices (and the GPUI apps), maintained
  by avias8 and Triskae. Task 5.18 (iOS in Tauri) is dropped.
- **`app/installer`** (the minimal graphical installer of #718) stays in this repository for the
  V4 release; after V4 it moves to the Tauri repository or is replaced by an install flow on
  `hng-core` (see 6.2).

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 5.1 | Decide the base: continue the new interface (`frontend/`) or start a new unified one, and agree a design document | P1 | S | done (#314: new app, Svelte 5, Tauri 2, Rust library; design draft `docs/UI_DESIGN.md`) |
| 5.2 | The new app (Svelte 5), built by CI from the start and served by the Hub on request; tokens, type, shapes and base components; icons instead of emoji | P1 | M | done (skeleton #372, REST client #373, WebSocket client #374, tokens, theme and base components #375, overlays #376, served by the Hub at `/app/` #430, Phosphor icons #484, sign-in, sign out and admin-only pages #485, #491, #492, saved Hubs with a token each #493, dry-run banner #500, snackbar host #502); #430 not yet tested on hardware |
| 5.3 | Navigation: four tabs, routes for every screen, sub-page top bar; today's sections moved without changing what they do | P1 | M | in progress (router, navigation, app shell #378 merged; parity list in `docs/UI_INVENTORY.md`, #352; the shell's Hub status under the tab titles, offline banner and outdated app check #631 merged; the parity report `docs/PARITY_REPORT.md` #701 merged; configuration reloads held while a form is edited #698 closed without merge; what is typed kept over a live refresh, only the edited screen waiting, #722 merged; today's sections moved open) |
| 5.4 | Remote tab: activity picker, running remote, more keys, keyboard, switch activity | P1 | L | done (Remote tab at rest, starting and stopping an activity #509; the running remote with more keys and switch activity #538; the Bluetooth keyboard and touchpad #617; an activity start or power off followed while the WebSocket is down #630; an optional split layout with navigation and playback pages #558 merged; the standby grid of activity tiles with device shortcuts #692 merged; the keyboard's Home key apart from Android's Home #696 merged; commands pinned per device in the running remote's command list #668 merged; the keypad's keys sent to the device the Buttons step chose, and changeable by admins, #754 merged; a reassigned keypad key named after what it sends, or after a label of the admin's, #770 merged; a denser activity bar on wide windows, its activities wrapped instead of cut off, #769 merged; a Classic phone home screen, a compact list of activities and devices chosen on the App page, #800 merged) |
| 5.5 | Activities tab and the activity editor; buttons editor (on-screen, hard keys, gestures) | P1 | L | done (Activities tab and the activity editor #510; Test Live of the sequences and activity starts through the activity control #616; buttons editor: hard keys and gestures in the button map of Harmony RF remotes #540; on-screen buttons of activities and device pages #619; the activity editor's Buttons step, control roles on every paired remote, #625; the on-screen buttons edited from the running remote #642; the full icon picker for activities and on-screen buttons, and Buttons in the activity menu, #641; the transition simulator on the Activities tab #723 merged; Power Off's steps run when leaving Power Off made editable #743 merged) |
| 5.6 | Devices tab: list with badges, device page, add device (infrared, Bluetooth, plugin), settings, tools | P1 | L | done (Devices list and device page #508; add device #537 and device settings #539 merged; a device's commands #545 merged, the transport picker of a Combined device and the IR badge of plugin commands #615 merged; the full icon picker and custom icons #618 merged; add command: Bluetooth and MQTT #621, HTTP and TCP #624, plugin commands #626, IR learning and the Harmony archive #628, the community databases and a pasted code #643, all merged; the device page's remote with keypad, more keys, keyboard and touchpad #639 merged; the device selector and properties line of a device's page #644 merged; tools: IR lab, Send all and capture monitor #546, the Bluetooth keyboard with host picker and macro studio #622 merged; a device's inputs in its settings #648 merged; the SmartIR air-conditioner picker #659 merged; a Home Assistant command's label and control, with no slider sent without a value, #653 merged); the test of a Bluetooth script from the custom code (`docs/UI_INVENTORY.md` 7.4.06) #703 merged; the format choice of IR learning with the NEC and Harmony code fields #695 merged; a control panel built from an IR device's commands, with device shortcuts on the Remote tab, #853 open; custom icon management with an opt-in online icon catalog search and limits for icons on USB storage #868 open (draft) |
| 5.7 | Settings pages in the list and save-bar pattern, Remotes first | P1 | L | in progress (Remotes #506, Bluetooth and the Homatics B25 remote #513, Hub and System #507, Users and access, tokens, Hubs and first run #491, #514, Network and Integrations #515, Plugins and Backup #516; unsaved changes guard #503; button maps of Harmony RF remotes #540; USB storage on the System page #546; the App page: its language field #631 merged, a System choice in the language list #636 and the theme choice and About #638 merged, haptics open; the Wi-Fi country on the Network page #649 merged; the Bluetooth remote and the keyboard on the Settings list #651 merged; on the button map page, clearing a slot's map and renaming a key layer #658 merged, an activity's favourites grid #661 merged, the key pressed on the remote highlighted #693 merged; unpairing the Bluetooth remote #686 merged; search on the Plugins page #697 merged; a denser button map page on wide windows #769 merged; the Linux 6.18 switch shown for a remote slot that needs it #749 merged) |
| 5.8 | State strip and repair sheet (needs 3.7, 3.8) | P1 | M | open |
| 5.9 | Light theme, accessibility pass, language pass | P1 | M | in progress (six-language support of the new app #377 merged; a language change that keeps what a form holds, tested in #630 merged; the theme choice (System, Dark, Light) with Light checked on the main screens #638 merged; Norwegian Bokmål and Nynorsk #654 merged; the axe-core audit of 22 screens in Light and Dark, with its fixes, #655 merged; the Light review of the overlays with the scrim fix #666 and the reduced motion check #673 merged; the keyboard pass #663 and long texts and 200 % text at 360 px #664 merged; the remote's keypad at 200 % text #665 merged; a screen reader pass and a language pass over the screens open) |
| 5.10 | Legacy interface and `frontend/` retired | P1 | S | in progress (the new app served at `/` by default, the legacy web UI kept at `/index.html`, #700 merged; the legacy interface and `frontend/` removed open) |
| 5.11 | Android app in Tauri, replacing the Capacitor app (same app id and signing key, so it updates in place): Hub discovery and connect screen, haptics, volume keys | P1 | M | moved to `Harmony-NG/harmony-ng-tauri` (#314) |
| 5.12 | Android extras, each a small native plugin: Quick Settings tile, home-screen widget, notification and lock-screen remote, deep links | P2 | L | moved to `Harmony-NG/harmony-ng-tauri` (#314) |
| 5.13 | Desktop app in Tauri (Windows, macOS, Linux): the same app, discovery, tray menu, media keys, and the Hub and remote tools of 5.17 with no external scripts | P1 | L | moved to `Harmony-NG/harmony-ng-tauri` (#314) |
| 5.14 | Size budget measured at each release; nothing loaded from the internet to draw a screen; first on today's interface: load only the chosen language, and the remote preview's wasm only where it is used | P1 | S | in progress (first-load and whole-app size budgets of the new app in CI #524, the whole-app budget raised from 500 to 700 KiB #627 merged; on today's interface the translation keys shipped once, with a smaller static file cache on 32 MB Hubs, #560 merged; in the new app one stylesheet for the whole app #678 merged, the translations shipped without their keys #675 merged; the measure at each release, the chosen language only and the remote preview's wasm open) |
| 5.15 | Every interface text behind translation keys, six languages (machine translated, human review later) | P1 | M | done (#235); human review open |
| 5.16 | Proof of concept: the Remote tab in Tauri on Linux, Windows and Android against a Hub; Hub API calls through the Tauri HTTP plugin; mDNS discovery on Android; size served by the Hub measured | P1 | S | moved to `Harmony-NG/harmony-ng-tauri` (#314) |
| 5.17 | Rust library for the device tools, also built as a command-line tool: discovery, USB (Hub and remote), firmware, Wi-Fi over USB, backup and restore, deploy and update, the Linux 6.18 install, the stock configuration import; ported from the Python tools one at a time, each tested on a Hub and a remote before its script is retired | P1 | L | in progress (#370: hng-core and the hng command line, M0; contracts of the step engine, journal, events and redaction #547 merged; the ssh module #550 merged; the step engine #551 merged; the ssh follow-up (host key recorded after the login, records file lock, exit code 14) #603 merged, brought to `main` by #614; Hub discovery over mDNS #604 merged; signed release verification and `hng release verify` #605 merged; the frames of the Hub's USB HID protocol #732 merged; a Hub's state read over USB or the network with `hng hub status` #794 open; a Hub's Wi-Fi set and an SSH key installed over USB with `hng hub wifi` and `hng hub ssh-key` #796 open; the device steps (USB, firmware, Wi-Fi over USB, backup and restore, deploy and update, the Linux 6.18 install, the stock configuration import) open) |
| 5.18 | iOS app in Tauri (needs an Apple developer account; until then the Hub's page on the home screen) | P2 | M | dropped (#314: the Apple apps are in `Harmony-NG/harmony-ng-apps`) |
| 5.19 | Signing and distribution: Windows (SignPath Foundation, free for open-source projects), Android APKs on the releases, macOS unsigned with a guide until there is an Apple developer account | P1 | S | moved to `Harmony-NG/harmony-ng-tauri` (#314) |
| 5.20 | Releases of `app/ui` and `hng-core` for `Harmony-NG/harmony-ng-tauri`: their own tags, built and published by CI apart from the firmware's `v*` tags, so the Tauri shell pins to them; the `hng` binaries of this repository's releases signed (Windows and macOS) | P1 | M | open |
| 5.21 | Local MCP server for Harmony-NG Hubs (`hng-mcp` in `app/mcp`, agreed in #314): an MCP client reads a Hub's status, activities, devices, plugins and remotes through its HTTP API and, when granted, starts an activity or powers off; over stdio or Streamable HTTP, with the Hub's identity checked before a token is sent | P2 | M | done (#577); 32 tools in two permission tiers with `dry_run` previews and an audit log #821 open; Tier 3 admin authoring tools behind `--enable-admin` #860 open; live events, resources, prompts and `hng-mcp init` #861 open |

## Phase 6. Setup and operations

Goal: a first install that a non-developer finishes, updates that cannot leave a device half
written, more ways to get device codes. Exit test: a new user goes from a stock Hub to a working
activity with the documented steps only, and an interrupted update leaves the Hub running the old
version.

| Id | Task | Pri | Size | Status |
|---|---|---|---|---|
| 6.1 | Deploy and update with a preflight (space, versions, reachability), staged files, verified switch-over and automatic roll back, on Hub and remote | P1 | L | in progress (signed updates, verify then install #197, atomic remote install #198, remote falls back to `remote_ui.bak` #199, deploy dry run #61, real update state and service restart #249, #326, #328, room check before writing #322, #323, #324, Ed25519 checks #254, #276, kernel checksum check #344, power-loss warning #393; the update archive freed from RAM before the room check, for 32 MB Hubs, #578 merged; the installed web app kept when the new one cannot be unpacked in a file-by-file update #739 merged; the web UI sent to the Hub in one transfer, staged and checked before it is moved into place, #772 merged; plugin programs parked in RAM during an update with little free flash, #822 open; a running program's new copy counted in full by the room check #839 merged; automatic roll back of a Hub update open) |
| 6.2 | One guided installer for the first install (root, back up, install, migrate stock configuration) with a dry run | P1 | L | in progress (`tools/install_hub.py`: root, back up, Linux 6.18 and deploy with the stock configuration import in one command, resumable, with JSON events for a graphical installer, #712 merged; a minimal graphical installer in Tauri on those events #718 merged, in this repository for V4, then moved to `Harmony-NG/harmony-ng-tauri` or replaced by an install flow on `hng-core`; in the graphical installer, the remote tools opened in a terminal after the Hub #756 merged; one language throughout with a theme choice #757 and a portable app in each release with its own Python #755, both merged; the Hubs on the network found, and a Harmony-NG Hub updated over it, in the graphical installer #773 merged; a Hub that already runs Harmony-NG, plugged in over USB, taken over SSH instead of rooted, #774 merged; the installer's remote steps run again with each release, and a remote's new host key at 192.168.2.1 accepted, #777 merged; a screen remote installed in one command, in the graphical installer too, in place of the terminal of #756, #784 merged; a Hub that takes another DHCP address after the deploy found again by the verify step of `tools/install_hub.py` on the same subnet, checked against its pinned host key, #810 open; Cancel that ends every tool of the install but never cuts a kernel write, and a remote already on the release's Linux 6.18 not written again, #828 merged; a Hub at an address typed in updated from the graphical installer #837 merged; after the install, the plugins of a beta Hub updated, no icons question on a Hub that has its icons and `/etc/harmony_version` kept in step, #838 merged, not yet tested on hardware; the Hub and remote deploy steps working with older OpenSSH clients without the `scp -O` option, such as macOS Monterey's, #846 merged; a dry run open) |
| 6.3 | Setting up a factory-fresh Hub without a Logitech account: research, then document or automate | P2 | M | not needed: Harmony-NG installs on a factory-fresh Hub with no Logitech account the same way as on a set-up Hub |
| 6.4 | Infrared encoder coverage: list of protocols seen in the stock database against the encoder, add the missing common ones | P1 | M | done (Samsung and Toshiba #47, Sky 28 Bit #279, stock polarity #282, START once #283, RC5 toggle #286, press frames as stock #288, #353, all 631 protocols of the stock IR archive #371); left from the #371 review: the gap between parts hides leading spaces in 5 protocols; repeat frames written inside a Toshiba 32 Bit start group and every pair of a multi-token Samsung 16 and 20 Bit group kept, through the table-driven encoder, #734 merged |
| 6.5 | Code import from more formats (Pronto, Flipper, LIRC, pasted lists) with a preview that explains what was skipped | P1 | M | in progress (learning from the Hub's IR receiver #98, #291, capture mode #104; Pronto, Flipper, LIRC and SmartIR import in the IR wizard; SmartIR AC and Broadlink Base64 #347; in the new app, Flipper, irdb, LIRC and SmartIR files and a pasted code, with the commands the Hub cannot send marked and counted, #643 merged; ReadyWare JSON files in the new app #694 open; a preview that says why a command was skipped, and pasted lists in the new app, open) |
| 6.6 | Backup and restore: one bundle, checked before restore, secrets left out unless asked | P1 | M | in progress (`backup_hub.py`, complete archives only #131; remote backup #72; import checked before it is applied #195; slot table restore #277; import/export slot #400) |
| 6.7 | Hub tests on the real MIPS binaries under emulation in CI | P2 | L | open |
| 6.8 | Reproducible builds with pinned toolchains and published checksums | P2 | M | in progress (BTstack pinned #69, web UI archives without time stamps #141, BearSSL and BusyBox in the repository #312, reproducible BusyBox #323; toolchain upgrade to Bootlin 2026.08-1 #367 merged; published checksums open) |
| 6.9 | Return to stock: one documented, tested command for Hub and remote | P2 | M | in progress (`restore_stock.py`, `factory_reset.py`, `rollback_kernel6.py` for 6.18 Hubs #309, #396; a restore whose reboot cuts the SSH session no longer reported as failed #594 merged; `rollback_kernel6.py` on 32 MB Hubs, through the overlayfs remount and with a wait on the Hub's other addresses, #785 merged; no end-to-end test) |
| 6.10 | Container image that installs and updates a Hub for users without a development machine | P2 | M | open |
| 6.11 | Recovery when the Hub is on no network: Wi-Fi set over USB from a computer, as the stock firmware did | P1 | M | done (#234, #236); emergency boot path and an Ethernet adapter on the port not yet tested on hardware; on 6.18 also after a factory reset (#396, not yet tested on hardware) |
| 6.12 | Free flash on the Hub: one copy of the SSH server, stock resources that can be emptied | P1 | S | done (#239, #246, #254, #255, #258, #264) |
| 6.13 | RF protocol version exchanged between Hub and remote, so mixed versions are detected | P2 | M | open (deferred in #220) |
| 6.14 | Allow OTA using dev/beta builds, OTA from PRs: an update channel besides the releases, so a Hub and its remotes can take a development or beta build, or the build of a pull request, for testing | P2 | M | done (beta channel #305, development builds #329, keys and Environment #405; nightly builds published on `ota-dev`); not yet installed on a Hub |
| 6.15 | Linux 6.18 system for the Hub and the screen remotes: kernel, root file system, install and roll back tools | P1 | L | in progress (Hub: base of v4.0.0, #308, #309, #310, #332, #335, #344, #345, #363, #390, #393, #396; screen remotes: experimental, installed by hand, #365; toolchain upgrade to the 64-bit time platform #367 merged (the final 4.0.0 is its first release, not yet released), its transition release #416 merged, its development builds over the air #417 merged; stock assets and boot support on the screen remotes' 6.18 #421 merged; RF startup fix #410 merged; fix for the Hub panics during AR9330 radio resets #435 merged, its follow-up that keeps the crystal's load capacitors while the radio is programmed #611 merged; IPv6 as a kernel module, for a Matter bridge plugin, #438 merged; smaller kernels #442, smaller root file systems #443, USB storage and USB Wi-Fi as kernel module packages #444, all merged; the screen remotes' stock root squashfs mounted without a UBIFS attempt #445 merged; the shared C library in the screen remotes' 6.18 root file system and a smaller `remote_ui` sent to them over RF #446 merged; install and boot fixes #474, #478, #481, #499, #520 merged; Wi-Fi channels 12 and 13 and a Wi-Fi country setting #541 merged; kernel module packages carried over an update #543 merged (#542, a larger flash size estimate, closed: the current estimate is right); no static at the screen remotes' wake after a deep standby #677 merged; Bluetooth through a Hub factory reset (the stock key files of the Bluetooth chip kept) and started without those files #685 merged; the DHCP server of the screen remotes' USB link back when the cable is plugged in again #745 merged; stale kernel modules in the screen remotes' upper layer removed at a Linux 6.18 update, other shadowing files listed, #782 merged; the screen remotes' watchdog fed on Linux 6.18 when no `remote_ui` starts (as on the switch from stock), #793 merged; the flash backup of `install_kernel6.py` read again in blocks after a stalled read, before the switch from stock, #798 open; a Hub that takes another DHCP address at its first Linux 6.18 boot found again by `install_kernel6.py` on the same subnet, checked against its pinned host key, #806 open; the IR driver of the screen remotes' Linux 6.18 sending queued buffers as one transfer and stopping a stalled one #836 merged; #365, #390, #393, #396, #410, #416, #442, #443, #444, #445, #446, #543, #677 not yet tested on hardware) |
| 6.16 | Harmony Pro 2400 support: LAN rooting, Linux 6.18, install guide | P2 | M | done (LAN rooting, Linux 6.18 and install guide #397; Ethernet bridge in BusyBox #357); #397 not yet tested on hardware; an Ethernet address asked for on a Pro 2400 when Harmony-NG is not running (first Linux 6.18 boot, factory reset, emergency boot) #760 merged; a Pro 2400 kernel that does not start recovered by loading the normal kernel into RAM over serial or TFTP, in the unbrick guide, #813 merged; infrared on all seven outputs of a Pro 2400 through its output controller #840 merged; the seven outputs in the new app's add device wizard, with All and None, and a list of the outputs with a test pulse each on the System page, #850 open |
| 6.17 | Harmony Smart Keyboard on the RF link: the model recognised, its keys and QWERTY map on its own slot; paired USB dongles shown as screenless | P2 | M | done (#505); all six key slots of a keyboard report read, so a single key press is not taken as a release, #855 open |
| 6.18 | Remote simulator for developers: the firmware's remote UI built to WASM, run in a browser or from an MCP client with a scripted Hub, frame by frame, with no Hub or remote | P2 | L | done (`tools/remote_simulator`, `docs/REMOTE_SIMULATOR.md`, #730); the build, render, hit-test and live hot-swap iteration loop with live swipe preview #864 open; UI review tools (hit-region overlay, scenario bookmarks, hit-target checks, contact sheets) on top of it #865 open (draft, on #864) |
| 6.19 | Themes for the touch remotes beyond colours: layout options in `theme.json` (flat rows, footer navigation, telephone keypad) that any theme can combine, and the optional Original theme | P2 | M | done (#523); Aurora, Dusk and Tide in the Original family #670 merged; the running activity stopped from its power glyph on themes with footer navigation #669 merged; Aurora, Dusk and Tide as colour themes with a refreshed touchscreen UI #742 open; Aurora, Dusk and Tide sharing the Original theme's fonts and icons (`palette_of` and `assets`), with the remote's update size checked against the RF limit, #816 merged |
| 6.20 | The firmware on other hardware (generic Linux such as a Raspberry Pi, issue #720): platform hooks in `hub_daemon` with the Hub's own answers, a host build for Linux with glibc, Bluetooth address commands for controllers other than the Hub's CSR; the platform itself lives in its own project | P2 | M | done (platform hooks and `"platform"` in `/api/system-info` #790, `compile_all.sh host` #789, Bluetooth address commands for non-CSR controllers #788) |

## Dependencies

```
0 Foundation ──────────────────────────────────────────────> every release
1 Plugins ──(1.4, 1.5 reply and state)──┐
2 Keys ─────(2.3 command classes)───────┼──> 3 Engine ──(3.5, 3.7)──> 4 Home Assistant
                                        │         └─────(3.7, 3.8)──> 5.8 State and repair screens
5 One app (5.2 to 5.7) can start now ───┘
6 Setup and operations: independent
```

A possible cut into releases, for discussion: phase 0 and tasks 1.1 to 1.3 first; phase 2 next;
phase 3 together with the first tasks of phase 4, because they change the configuration format
once; phase 5 delivered screen by screen along the way.

## Not planned

- Running the stock Logitech engine next to Harmony-NG, or patching stock binaries.
- Cloud services, accounts or telemetry of any kind.
- Absolute values on keys (a volume level, a brightness percentage): remote keys are steps.
- Support for Hub firmware other than the versions the install guide names, until someone can
  test them.

## Tracking

The roadmap is the plan; the project board ("Harmony-NG", linked to this repository) holds the
state.

- **Board items:** every open task is a draft item titled `[<id>] <task>` (for example
  `[2.5] Long press on hard keys and on-screen buttons`), with the fields Status (Backlog, Ready,
  In progress, In review, Done), Phase, Priority, Size and Area. Tasks already done are not added.
- **Issues only when needed:** a draft item becomes an issue when someone starts the work or it
  needs a written decision. Discussion otherwise happens on Discord. Pull requests reference the
  issue (`Refs #<issue>`).
- **This document** changes when a task is added, dropped or moved between phases, or changes
  hands. The live status is on the board; the Status column here is refreshed at releases.

## Changes to this roadmap

| Version | Date | Change |
|---|---|---|
| 0.1 | 2026-11-13 | First proposal (not published) |
| 0.2 | 2026-11-18 | Status of every task after v2.4.2 and the work merged since; items of #17 with their status; tasks 0.13, 2.13, 4.9, 5.15, 6.11, 6.12, 6.13 added; tracking on the project board with draft items instead of one issue per task |
| 0.3 | 2026-11-24 | Task 3.7 says that `device_command` covers commands from every source (web UI and API sends give no event today); tasks 4.10 and 6.14 added from the board |
| 0.4 | 2026-11-24 | Task 2.14 (key layers) added with its pull request |
| 0.5 | 2026-11-30 | Phase 5 after discussion #314: task 5.1 done (new app, Svelte 5, Tauri 2, Rust library for the device tools, `docs/UI_DESIGN.md`); tasks 5.2, 5.10 to 5.14 updated; tasks 5.16 to 5.19 added; 5.13 raised to P1 |
| 0.6 | 2026-12-02 | Task 3.1 in progress: design proposal `docs/ACTIVITY_FSM_DESIGN.md` |
| 0.7 | 2026-12-06 | Phase 4 after discussion #351: 4.3 done (#380), 4.4 and 4.5 in progress, steps of the plan and who works on them; 3.5 stays with phase 3; the integration is WebSocket only; this document changes without a pull request |
| 0.8 | 2026-12-06 | Checked against every merged pull request: PR numbers added to the task statuses; 2.8, 5.2, 5.3, 6.5, 6.6, 6.8 in progress, 2.14 and 6.14 done; 6.4 credits #47 for the Samsung and Toshiba encoders; issue #17 rows updated; "Where the project stands" up to v4.0.0. Related pull requests carry a line pointing here and a `roadmap: phase N` label |
| 0.9 | 2026-12-06 | 1.4 and 1.5 back to open (no pull request implements them); 2.8 and 6.4 done (#392; #371) |
| 0.10 | 2026-12-06 | Tasks 1.11 (device model, done), 6.15 (Linux 6.18 system, in progress) and 6.16 (Harmony Pro 2400, in progress) added; IR learning recorded in 6.5; done rows whose pull requests still wait for a Hub test say "not yet tested on hardware" |
| 0.11 | 2026-12-06 | Pull requests of the integration's repository checked: 4.5 records the export step merged (ha-harmony-ng #84); 4.8 in progress (ha-harmony-ng #43, #46; #86 open) |
| 0.12 | 2026-12-06 | 4.7 is the integration's task, worded with what is done and what is left: in progress (ha-harmony-ng #8, #16); power switch and input select need 3.5 |
| 0.13 | 2026-12-06 | 4.8 done (ha-harmony-ng #86 merged) |
| 0.14 | 2026-12-06 | 6.16 done (#397 merged: Harmony Pro 2400 LAN rooting, Linux 6.18, install guide); not yet tested on hardware |
| 0.15 | 2026-12-06 | Cleanup references to issue #17 |
| 0.16 | 2026-12-07 | Open pull requests recorded: 1.1 on-demand plugins (#411), 6.15 RF startup fix on Linux 6.18 (#410); no status changed |
| 0.17 | 2026-12-07 | 6.15 records the RF startup fix on Linux 6.18 merged (#410), not yet tested on hardware; 6.15 stays in progress |
| 0.18 | 2026-12-07 | Open pull request recorded: 6.15 the transition release to the 64-bit time platform, the step before the toolchain upgrade #367 (#416); no status changed |
| 0.19 | 2026-12-07 | Open pull request recorded: 6.15 development builds over the air for the 64-bit time platform, the build pipeline part of #367 (#417); no status changed |
| 0.20 | 2026-12-08 | 5.2 records the Hub WebSocket client and live store merged (#374); 5.2 stays in progress |
| 0.21 | 2026-12-08 | Open pull requests recorded: 2.11 in progress (Favorites page per activity, #421); #421 also recorded in 4.6 (remote device limit 16 to 32) and 6.15 (stock assets and boot support on the screen remotes' Linux 6.18); 3.4 and 3.5 record the proposed device state formats (#420) and stay open |
| 0.22 | 2026-12-08 | 3.4 and 3.5 in progress: the device state formats merged (#420), the code open; open pull requests recorded: 4.4 the bridge, catalog and Home Assistant devices on the Hub (#423), 1.1 optional commands in plugin manifests (#422) |
| 0.23 | 2026-12-09 | 6.15 records the development builds over the air for the 64-bit time platform merged (#417); 6.15 stays in progress |
| 0.24 | 2026-12-09 | Open pull request recorded: device state, part 1 (#424): 3.4 records the module with the Bluetooth link and network probe sources and stays in progress; 3.7 in progress (the `device_state` event, `device_command` open) |
| 0.25 | 2026-12-09 | 6.15 records the transition release to the 64-bit time platform merged (#416), not yet tested on hardware; 6.15 stays in progress (toolchain upgrade #367 open) |
| 0.26 | 2026-12-10 | 1.1 records the optional commands in plugin manifests merged (#422); 1.1 stays done. 5.2 records the design tokens, theme and base components merged (#375); 5.2 stays in progress |
| 0.27 | 2026-12-10 | 5.2 records the overlay and feedback components merged (#376), 5.3 the router, navigation and app shell merged (#378); both stay in progress. 5.9 in progress: the six-language support of the new app merged (#377) |
| 0.28 | 2026-12-10 | Open pull request recorded: 5.2 the new app served by the Hub at `/app/`, next to the legacy web UI (#430); 5.2 stays in progress |
| 0.29 | 2026-12-10 | Open pull request recorded: 6.15 the fix for the Hub panics during AR9330 radio resets on Linux 6.18 (#435, issue #426); 6.15 stays in progress |
| 0.30 | 2026-12-10 | #421 merged: 2.11 done (Favorites page per activity with its editor); 4.6 in progress (remote device limit 16 to 32; the Home Assistant keys open); 6.15 records the stock assets and boot support on the screen remotes' Linux 6.18 and stays in progress |
| 0.31 | 2026-12-10 | #424 merged (device state, part 1): 3.4 done (the module with the Bluetooth link and network probe sources, `GET /api/device-state`), not yet tested on hardware; 3.7 records the `device_state` event merged and stays in progress (`device_command` open). 6.15 records the fix for the Hub panics during AR9330 radio resets merged (#435, issue #426) and stays in progress |
| 0.32 | 2026-12-10 | #367 merged (toolchain upgrade to Bootlin 2026.08-1, the 64-bit time platform): 6.8 records it and stays in progress (published checksums open); 6.15 records it and stays in progress (the final 4.0.0, its first release, not yet released) |
| 0.33 | 2026-12-11 | Open pull request recorded: device state, part 2 (#436): 3.5 records the reports of the `ha` source and the capability `device_state_reports` and stays in progress (reports of the `plugin` source wait on 1.5) |
| 0.34 | 2026-12-11 | Open pull request recorded: 5.7 in progress, the Add remote page of the new app's Settings for Harmony RF, Bluetooth LE and Sony BD remotes (#437, with the PS3 BD Remote bridge and Bluetooth pairing from the remote, which fit no task) |
| 0.35 | 2026-12-11 | Open pull request recorded: 6.15 IPv6 built as a kernel module on Linux 6.18, for a Matter bridge plugin (#438); 6.15 stays in progress |
| 0.36 | 2026-12-11 | Open pull requests recorded in 6.15: smaller Hub and Elite kernels (#442), smaller root file systems (#443), USB storage and USB Wi-Fi as kernel module packages (#444), the screen remotes' stock root squashfs mounted without a UBIFS attempt (#445); 6.15 stays in progress |
| 0.37 | 2026-12-11 | Open pull request recorded in 6.15: the shared C library in the screen remotes' Linux 6.18 root file system and a smaller `remote_ui` sent to them over RF (#446); 6.15 stays in progress |
| 0.38 | 2026-12-11 | #423 merged: 4.4 records the bridge and catalog, Home Assistant devices on the Hub and the device limit 32 to 96, not yet tested on hardware; 4.4 stays in progress (the `ha` transport and legacy web UI open) |
| 0.39 | 2026-12-12 | Open pull request recorded: 3.7 records the proposed `device_command` event formats (#453, `docs/API.md` section 14) and stays in progress (the `device_command` code open) |
| 0.40 | 2026-12-12 | New task 3.13: a route that powers one device with the Hub's own steps, asked for by the integration's power switch (4.7) |
| 0.41 | 2026-12-12 | 3.1 done: the design is agreed in discussion #452 (design 0.7 in #453). New task 3.14: a list of input names per device, which state reports, verified input steps and the integration's input select need |
| 0.42 | 2026-12-12 | 4.4: the `ha` transport (12.4) is taken over by alexdelprete while aurelmarius's account and discussion #351 are unreachable; the announcement of `ha_bridge` is asked in discussion #461 |
| 0.43 | 2026-12-12 | Open pull requests of the integration recorded: 4.1 in progress, state reports to the Hub (ha-harmony-ng #89, waits for #436), also recorded in 4.5 (state back of exported entities); 4.7 records the power switch and input select (ha-harmony-ng #88) and stays in progress |
| 0.44 | 2026-12-12 | #436 merged (device state, part 2): 3.5 records the reports of the `ha` source and the capability `device_state_reports`, not yet tested on hardware, and stays in progress (reports of the `plugin` source wait on 1.5); 4.1 no longer waits for it. #445 merged: 6.15 records the screen remotes' stock root squashfs mounted without a UBIFS attempt, not yet tested on hardware, and stays in progress |
| 0.45 | 2026-12-12 | Open pull request recorded: 3.3 in progress, Bluetooth acknowledgements and link events (#466: request ids, replies and pushed link events from `hub_btstack`, the capability `bt_ack`) |
| 0.46 | 2026-12-14 | #489 merged: 1.3, 1.4 and 1.5 done, 3.5 done (reports of the `plugin` source). #497 merged: 2.1, 2.2, 2.3, 2.5, 2.9, 2.10, 2.12 and 2.13 done, 2.14 records the editors; the statuses its own edit wrote name the pull requests again. Phase 5: 5.2 done (#430, #484, #485, #491, #492, #493, #500, #502); 5.4 (#509), 5.5 (#510), 5.6 (#508) and 5.14 (#524) in progress; 5.7 records the Settings pages (#503, #506, #507, #513, #514, #515, #516) and no longer names #437 (now a PS3 host fix only); open #537 to #540 recorded. 6.15 records #438, #442, #443, #444, #446 merged and the fixes #474, #478, #481, #499, #520; #541 open. New task 6.17: Harmony Smart Keyboard (#505) |
| 0.47 | 2026-12-14 | Integration pull requests merged: 4.1 (ha-harmony-ng #89, state reports) and 4.7 (ha-harmony-ng #88, power switch and input select), both in integration release 0.1.17 (not released yet) |
| 0.48 | 2026-12-14 | #466 merged: 3.3 done (Bluetooth acknowledgements and link events), not yet tested on hardware. #453 merged: 3.7 records the `device_command` formats and stays in progress (its code open); 3.1 names design 0.8. 4.5 records ha-harmony-ng #89 merged and stays in progress. Open pull requests recorded: 2.2 held IR frames without gaps (#544), 6.15 kernel module package fixes (#542, #543) |
| 0.49 | 2026-12-14 | Open pull requests recorded: 3.14 in progress, device inputs (#549); 5.6 a device's commands (#545) and the device tools (#546); 5.7 USB storage on the System page (#546); 5.17 the contracts of the app tools (#547); 5.6, 5.7 and 5.17 stay in progress |
| 0.50 | 2026-12-14 | Open pull requests recorded: 5.17 the step engine (#551) and the ssh module (#550); 5.17 stays in progress. 6.15: #542 closed without merge (the current flash size estimate of kernel module packages is right), #543 still open; 6.15 stays in progress |
| 0.51 | 2026-12-14 | #546 merged: 5.6 records the device tools (IR lab, Send all, capture monitor), 5.7 USB storage on the System page; both stay in progress. Open pull requests recorded: 3.13 in progress, power one device (#556); 4.4 the `ha` transport (#553), stays in progress |
| 0.52 | 2026-12-14 | Open pull requests recorded: 1.1 plugin updates staged with little free space (#561) and versioned corrections of plugin device settings (#563), 1.1 stays done; 5.14 the translation keys of today's interface shipped once (#560), 5.14 stays in progress |
| 0.53 | 2026-12-14 | Open pull request recorded: 1.1 the optional `kind` of plugin manifests and `unpacked_bytes` of repository entries, documented, with the size of a promoted `next` release (#570); 1.1 stays done |
| 0.54 | 2026-12-14 | #540 merged (button map of Harmony RF remotes): 5.5 records the hard keys of the buttons editor (on-screen buttons and gestures open), 5.7 the button maps; both stay in progress. #550 merged: 5.17 records the ssh module and stays in progress (#547, #551 open). #543 merged: 6.15 records the kernel module packages carried over an update, not yet tested on hardware, and stays in progress |
| 0.55 | 2026-12-14 | #541 merged: 6.15 records Wi-Fi channels 12 and 13 on Linux 6.18 (world regulatory domain) and the Wi-Fi country setting, and stays in progress |
| 0.56 | 2026-12-14 | 3.14 records the agreed rule for a reported input outside the device's list (entry taken with `input` null, listed in `inputs_dropped`; #549) |
| 0.57 | 2026-12-14 | #544 merged: 2.2 records the held IR frames sent without gaps between them and stays done. Open pull request recorded: 6.1 the update archive freed from RAM before the room check, for 32 MB Hubs (#578); 6.1 stays in progress |
| 0.58 | 2026-12-14 | #570 merged: 1.1 records the optional `kind` of plugin manifests and `unpacked_bytes` of repository entries and stays done. #538 merged: 5.4 records the running remote with more keys and switch activity and stays in progress (keyboard open). #537 and #539 merged: 5.6 records add device and device settings and stays in progress (#545 open). #578 merged: 6.1 records the update archive freed from RAM before the room check and stays in progress |
| 0.59 | 2026-12-15 | New tasks 4.11 (activity keys and favorites API: a client acts as a remote slot in the running activity) and 4.12 (the integration's media player on it), both open |
| 0.60 | 2026-12-15 | Open pull request recorded: 4.11 in progress, activity keys and favorites API (#588, goes after #553 of 4.4); 4.12 stays open |
| 0.61 | 2026-12-15 | #545 merged: 5.6 records a device's commands and stays in progress (the transport picker of a Combined device and the IR badge of plugin commands open). #560 merged: 5.14 records the translation keys of today's interface shipped once and stays in progress. Open pull request recorded: 4.4 aurelmarius's #450 for the `ha` transport, next to #553; 4.4 stays in progress |
| 0.62 | 2026-12-15 | 4.4: aurelmarius's #450 for the `ha` transport closed without merge; #553 stays open and 4.4 stays in progress |
| 0.63 | 2026-12-15 | Open pull request recorded: 6.9 a restore to stock whose reboot cuts the SSH session no longer reported as failed (#594); 6.9 stays in progress |
| 0.64 | 2026-12-15 | Open pull request recorded: 1.1 a storage fit hint on the marketplace cards of the new app, from `unpacked_bytes` of #570 (#601); 1.1 stays done |
| 0.65 | 2026-12-15 | Open pull requests recorded: 2.2 a held IR key that steps once per hold on devices that opt in (`repeatPerHold`, #606), 2.2 stays done; 5.17 the ssh follow-up (#603), Hub discovery over mDNS (#604) and signed release verification with `hng release verify` (#605), 5.17 stays in progress |
| 0.66 | 2026-12-15 | #561 merged: 1.1 records the plugin updates staged with little free space, not yet tested on hardware, and stays done (#563 open) |
| 0.67 | 2026-12-15 | Open pull request recorded: 1.1 device sequences declared in plugin manifests (`transport: "macro"` with `macroSteps`) and `stopOnError` on macro steps (#609); 1.1 stays done |
| 0.68 | 2026-12-15 | #547 merged: 5.17 records the contracts of the app tools and stays in progress (#551 open). Open pull request recorded: 6.15 the follow-up for the AR9330 crashes during Wi-Fi resets, the crystal's load capacitors kept while the radio is programmed (#611, issue #426); 6.15 stays in progress |
| 0.69 | 2026-12-16 | #551, #604 and #603 (brought to `main` by #614) merged: 5.17 records the step engine, Hub discovery over mDNS and the ssh follow-up, and stays in progress (#605 open). Open pull requests recorded: 5.4 the Bluetooth keyboard and touchpad (#617), 5.5 Test Live of the sequences and activity starts through the activity control (#616), 5.6 the transport picker of a Combined device and the IR badge (#615) and the full icon picker and custom icons (#618); all stay in progress |
| 0.70 | 2026-12-16 | #553 merged: 4.4 records the `ha` transport (12.4), not yet tested on hardware, and stays in progress (legacy web UI and the `ha_bridge` announcement open). Open pull requests recorded: 5.4 a transition followed while the WebSocket is down (#630); 5.5 the on-screen buttons of activities and device pages (#619) and the activity editor's Buttons step (#625); 5.6 the add-command creators (#621, #624, #626, #628) and the Bluetooth keyboard tool (#622); 5.9 the language change that keeps form values (#630); 5.14 the whole-app budget raised to 700 KiB (#627); all stay in progress |
| 0.71 | 2026-12-16 | Open pull request recorded: 5.3 the shell's Hub status, offline banner and outdated app check, 5.7 the language field of the App page (#631); both stay in progress |
| 0.72 | 2026-12-16 | #605 merged: 5.17 records the signed release verification and `hng release verify`, names the device steps still open, and stays in progress |
| 0.73 | 2026-12-16 | #630 merged: 5.4 records an activity start or power off followed while the WebSocket is down, 5.9 the language change that keeps what a form holds; both stay in progress. #615 merged: 5.6 records the transport picker of a Combined device and the IR badge of plugin commands and stays in progress. #627 merged: 5.14 records the whole-app budget raised to 700 KiB and stays in progress |
| 0.74 | 2026-12-16 | Open pull request recorded: 4.4 the legacy web UI for Home Assistant devices, the value editor of 12.4 and the announcement of `ha_bridge`, agreed in #461 (#633); 4.4 stays in progress |
| 0.75 | 2026-12-16 | #549 merged (device inputs): 3.14 records the list with its checks, the read APIs, the stock migration, the legacy editor and the check of a reported `input`, not yet tested on hardware, and stays in progress (the new app's editor open). #631 merged: 5.3 records the shell's Hub status, offline banner and outdated app check, 5.7 the language field of the App page; both stay in progress. Open pull request recorded: 5.7 a System choice in the language list (#636) |
| 0.76 | 2026-12-16 | #556 merged: 3.13 done (`POST /api/device-power`, with the WebSocket and MQTT action `device_power`), not yet tested on hardware. #617 merged: 5.4 done (the Bluetooth keyboard and touchpad complete the Remote tab). #619 merged: 5.5 records the on-screen buttons of activities and device pages and stays in progress. #618 merged: 5.6 records the full icon picker and custom icons and stays in progress |
| 0.77 | 2026-12-16 | #616 and #625 merged: 5.5 records Test Live of the sequences with activity starts through the activity control, and the activity editor's Buttons step; open #642 (on-screen buttons edited from the running remote) and #641 (full icon picker for activities and on-screen buttons, Buttons in the activity menu) recorded; 5.5 stays in progress (gestures open). #621, #624, #626, #628 and #622 merged: 5.6 records the add-command creators and the Bluetooth keyboard tool; open #639 (the device page's remote) recorded; 5.6 stays in progress (community databases open). Open pull request recorded: 5.7 the theme choice and About of the App page (#638); 5.7 stays in progress |
| 0.78 | 2026-12-16 | #558 merged: 5.4 records the optional split layout of the running remote and stays done. #641 merged: 5.5 records the full icon picker for activities and on-screen buttons and Buttons in the activity menu, and stays in progress (#642 open, gestures open). #639 merged: 5.6 records the device page's remote; open #643 (community databases and a pasted code) recorded; 5.6 stays in progress. #636 and #638 merged: 5.7 records the System language choice, the theme choice and About, and stays in progress (haptics open); 5.9 records the theme choice with Light checked on the main screens and stays in progress. Open pull request recorded: 6.5 the new app's import of Flipper, irdb, LIRC and SmartIR files and a pasted code (#643); 6.5 stays in progress |
| 0.79 | 2026-12-16 | #642 merged: 5.5 done (the on-screen buttons edited from the running remote; the gestures are in the button map since #540). #643 and #644 merged: 5.6 records the community databases and a pasted code, and the device selector and properties line of a device's page; open #648 (a device's inputs) recorded; 5.6 stays in progress (the SmartIR air-conditioner picker open). #643 merged: 6.5 stays in progress (a preview that says why a command was skipped, and pasted lists in the new app, open). #611 merged: 6.15 records the crystal's load capacitors kept while the radio is programmed and stays in progress. Open pull requests recorded: 3.14 the new app's inputs editor (#648); 5.7 the Wi-Fi country on the Network page (#649) and the Bluetooth remote and keyboard on the Settings list (#651); both stay in progress |
| 0.80 | 2026-12-16 | #648 merged: 3.14 done (the new app's inputs editor), #549 not yet tested on hardware. #648, #659 and #653 merged: 5.6 done (a device's inputs, the SmartIR air-conditioner picker, a Home Assistant command's label and control); the test of a Bluetooth script open. #649, #651 and #658 merged: 5.7 records the Wi-Fi country, the Bluetooth remote and keyboard on the Settings list, clearing a slot's map and renaming a key layer; open #661 (an activity's favourites grid) recorded; 5.7 stays in progress. #654 and #655 merged: 5.9 records Norwegian Bokmål and Nynorsk and the axe-core audit; open #663, #664, #665 and #666 (keyboard, 200 % text, Light review) recorded; 5.9 stays in progress |
| 0.81 | 2026-12-16 | Open pull request recorded: 5.9 the reduced motion check of the new app (#673); 5.9 stays in progress |
| 0.82 | 2026-12-16 | Open pull requests recorded: 5.14 the new app's translations shipped without their keys (#675) and one stylesheet for the whole app (#678); 6.15 no static at the screen remotes' wake after a deep standby on Linux 6.18 (#677); both stay in progress |
| 0.83 | 2026-12-16 | #666 and #673 merged: 5.9 records the Light review of the overlays with the scrim fix and the reduced motion check, and stays in progress (#663, #664, #665 open; a screen reader pass and a language pass open). #678 merged: 5.14 records one stylesheet for the whole app and stays in progress (#675 open) |
| 0.84 | 2026-12-16 | #663 and #664 merged: 5.9 records the keyboard pass with focus kept clear of the sticky bars, and long texts and 200 % text at 360 px, and stays in progress (#665, the remote's keypad at 200 % text, open; a screen reader pass and a language pass open) |
| 0.85 | 2026-12-16 | Open pull request recorded: 6.15 Bluetooth through a Hub factory reset on Linux 6.18, with the stock key files of the Bluetooth chip kept, and a start without those files (#685, issue #602); 6.15 stays in progress |
| 0.86 | 2026-12-16 | #661 merged: 5.7 records an activity's favourites grid on the button map page and stays in progress (haptics open). #685 merged: 6.15 records Bluetooth through a Hub factory reset, with the stock key files of the Bluetooth chip kept, and a start without those files, and stays in progress |
| 0.87 | 2026-12-16 | #588 merged: 4.11 done (activity keys and favorites API), not yet tested on hardware. #609 merged: 1.1 records the device sequences declared in plugin manifests and `stopOnError` on macro steps, and stays done. #686 merged: 5.7 records unpairing the Bluetooth remote and stays in progress. Open pull requests recorded: 5.10 in progress, the new app served at `/` by default with the legacy web UI at `/index.html` (#700); 5.3 the parity report (#701) and configuration reloads held while a form is edited (#698), stays in progress; 5.4 the standby grid of activity tiles (#692) and the keyboard's Home key (#696), stays done; 5.6 the format choice of IR learning (#695), stays done; 5.7 the key pressed on the remote highlighted in the button map (#693) and search and a type filter on the Plugins page (#697), stays in progress; 6.5 ReadyWare JSON files in the new app (#694), stays in progress |
| 0.88 | 2026-12-17 | #562 merged: 1.1 records a marketplace update bound to one release, with ambiguous sources refused, and stays done. #665 merged: 5.9 records the remote's keypad at 200 % text and stays in progress (a screen reader pass and a language pass open). #698 closed without merge: 5.3 says so and stays in progress. Open pull requests recorded: 5.6 the test of a Bluetooth script from the custom code (#703), stays done; 6.2 in progress, the one-command Hub install `tools/install_hub.py` (#712) |
| 0.89 | 2026-12-17 | #601 merged: 1.1 records the storage fit hint in the new app's marketplace and stays done. #594 merged: 6.9 records a restore whose reboot cuts the SSH session no longer reported as failed, and stays in progress (no end-to-end test). Open pull request recorded: 6.2 a minimal graphical installer in Tauri on the JSON events of `tools/install_hub.py` (#718); 6.2 stays in progress |
| 0.90 | 2026-12-17 | #703 merged: 5.6 records the test of a Bluetooth script from the custom code and stays done (#695 open) |
| 0.91 | 2026-12-17 | #701 merged: 5.3 records the parity report `docs/PARITY_REPORT.md` and stays in progress (today's sections moved open) |
| 0.92 | 2026-12-17 | Open pull requests recorded: 5.3 what is typed kept over a live refresh, the follow-up of #698 (#722), stays in progress; 5.5 the transition simulator on the Activities tab (#723), stays done |
| 0.93 | 2026-12-17 | #564 merged: 1.1 records that a plugin update whose program cannot start fails and the previous version is started again, and stays done (#563 open). #696 merged: 5.4 records the keyboard's Home key apart from Android's Home and stays done. #695 merged: 5.6 records the format choice of IR learning with the NEC and Harmony code fields and stays done. #675 merged: 5.14 records the new app's translations shipped without their keys and stays in progress |
| 0.94 | 2026-12-17 | #722 merged: 5.3 records what is typed kept over a live refresh and stays in progress (today's sections moved open). #723 merged: 5.5 records the transition simulator on the Activities tab and stays done. #693 merged: 5.7 records the key pressed on the remote highlighted in the button map and stays in progress (#697 open, haptics open). #700 merged: 5.10 records the new app served at `/` by default with the legacy web UI at `/index.html`, and stays in progress (the legacy interface and `frontend/` removed open). #712 merged: 6.2 records the one-command Hub install `tools/install_hub.py` and stays in progress (#718 open, a dry run open). #634 merged: 4.4 records the two other points of #450 (a press refused with 503 not counted for the duplicate filter, `test_ha_command` under the sanitizers) and stays in progress (#633 open) |
| 0.95 | 2026-12-17 | #692 merged: 5.4 records the standby grid of activity tiles with device shortcuts and stays done. #718 merged: 6.2 records the minimal graphical installer in Tauri on the JSON events of `tools/install_hub.py` and stays in progress (a dry run open) |
| 0.96 | 2026-12-17 | Phase 5 after the decision in discussion #314: the Tauri shell gets its own repository, `Harmony-NG/harmony-ng-tauri`, on tagged versions of `app/ui` and `hng-core`, which stay here with the firmware and `hng`; 5.11, 5.12, 5.13, 5.16 and 5.19 moved there; 5.18 dropped; new task 5.20: own tags and CI releases of `app/ui` and `hng-core`, and signed `hng` binaries (the Apple apps are in `Harmony-NG/harmony-ng-apps`). 6.2 records that `app/installer` stays here for V4, then moves to the Tauri repository or is replaced by an install flow on `hng-core`; 6.2 stays in progress |
| 0.97 | 2026-12-17 | #668 merged: 5.4 records commands pinned per device in the running remote's command list and stays done. #697 merged: 5.7 records search on the Plugins page (the type filter was dropped) and stays in progress (haptics open). #677 merged: 6.15 records no static at the screen remotes' wake after a deep standby, not yet tested on hardware, and stays in progress. New task 6.18: the remote simulator for developers, done (#730). Open pull requests recorded: 5.17 the frames of the Hub's USB HID protocol in `hng-core` (#732), stays in progress; 6.4 the repeat frames inside a Toshiba 32 Bit start group (#734), stays done |
| 0.98 | 2026-12-17 | Open pull request recorded: 3.14 the input picked at an activity start from a device's source menu or with a key that steps through the inputs (#735); 3.14 stays done |
| 0.99 | 2026-12-17 | Open pull request recorded: 6.1 the installed web app kept when the new one cannot be unpacked in a file-by-file update (#739); 6.1 stays in progress |
| 0.100 | 2026-12-17 | New task 5.21: the local MCP server for Harmony-NG Hubs (`hng-mcp` in `app/mcp`, over stdio or Streamable HTTP), done (#577) |
| 0.101 | 2026-12-17 | #739 merged: 6.1 records the installed web app kept when the new one cannot be unpacked in a file-by-file update, and stays in progress (automatic roll back of a Hub update open) |
| 0.102 | 2026-12-18 | #743 merged: 5.5 records Power Off's steps run when leaving Power Off made editable, and stays done. New task 6.19: themes for the touch remotes beyond colours (layout options in `theme.json`, the optional Original theme), done (#523); open #742 (more colour themes with a refreshed touchscreen UI) recorded. Open pull request recorded: 6.15 the DHCP server of the screen remotes' USB link back when the cable is plugged in again (#745); 6.15 stays in progress |
| 0.103 | 2026-12-18 | #732 merged: 5.17 records the frames of the Hub's USB HID protocol in `hng-core` and stays in progress. #745 merged: 6.15 records the DHCP server of the screen remotes' USB link back when the cable is plugged in again, and stays in progress. #670 and #669 merged: 6.19 records Aurora, Dusk and Tide in the Original family and the running activity stopped from its power glyph on themes with footer navigation, and stays done (#742 open). #689 merged: 2.2 records a Bluetooth command's key-name code sent and saved Bluetooth scripts run by the Hub from keys and activities, not yet tested on hardware, and stays done. Open pull requests recorded: 5.4 the keypad's keys sent to the device the Buttons step chose (#754), stays done; 6.2 the installer app in one language with a theme choice (#757), the remote tools opened in a terminal (#756) and a portable app in each release (#755), stays in progress; 6.16 an Ethernet address asked for on a Pro 2400 without Harmony-NG (#760), stays done |
| 0.104 | 2026-12-18 | #754 merged: 5.4 records the keypad's keys sent to the device the Buttons step chose, and changeable by admins, and stays done. #756 merged: 6.2 records the remote tools opened in a terminal after the Hub in the graphical installer, and stays in progress (#757 and #755 open, a dry run open). #760 merged: 6.16 records an Ethernet address asked for on a Pro 2400 when Harmony-NG is not running, and stays done |
| 0.105 | 2026-12-18 | #757 and #755 merged: 6.2 records the graphical installer in one language with a theme choice and a portable installer app in each release with its own Python, and stays in progress (a dry run open). Open pull request recorded: 2.2 one press per key from a BLE remote, with holds from a timer for remotes that send no repeats (#762); 2.2 stays done |
| 0.106 | 2026-12-18 | Open pull request recorded: 5.4 a reassigned keypad key named after what it sends, or after a label of the admin's, the follow-up of #754 (#770); 5.4 stays done |
| 0.107 | 2026-12-18 | #770 merged: 5.4 records a reassigned keypad key named after what it sends, or after a label of the admin's, and stays done. #734 merged: 6.4 records the repeat frames inside a Toshiba 32 Bit start group and every pair of a multi-token Samsung 16 and 20 Bit group kept, through the table-driven encoder, and stays done (the gap between parts in 5 protocols open). Open pull request recorded: 2.14 key layers for a Bluetooth remote, on the Hub and the new app's Bluetooth remote page (#771); 2.14 stays done |
| 0.108 | 2026-12-18 | Open pull requests recorded: 6.1 the web UI sent to the Hub in one transfer, staged and checked before it is moved into place (#772), stays in progress; 6.2 the Hubs on the network found, and a Harmony-NG Hub updated over it, in the graphical installer (#773), stays in progress |
| 0.109 | 2026-12-18 | #772 merged: 6.1 records the web UI sent to the Hub in one transfer, staged and checked before it is moved into place, and stays in progress (automatic roll back of a Hub update open). #773 merged: 6.2 records the Hubs on the network found, and a Harmony-NG Hub updated over it, in the graphical installer, and stays in progress (a dry run open). Open pull requests recorded: 6.2 a Harmony-NG Hub on USB taken over SSH instead of rooted (#774), and the installer's remote steps run again with each release with a remote's new host key at 192.168.2.1 accepted (#777); 6.2 stays in progress |
| 0.110 | 2026-12-18 | #774 and #777 merged: 6.2 records a Harmony-NG Hub on USB taken over SSH instead of rooted, and the installer's remote steps run again with each release with a remote's new host key at 192.168.2.1 accepted, and stays in progress (a dry run open) |
| 0.111 | 2026-12-18 | #782 merged: 6.15 records the stale kernel modules in the screen remotes' upper layer removed at a Linux 6.18 update, with the other shadowing files listed, and stays in progress |
| 0.112 | 2026-12-18 | Open pull requests recorded: 6.2 a screen remote installed in one command, in the graphical installer too (#784), stays in progress; 6.9 `rollback_kernel6.py` on 32 MB Hubs, through the overlayfs remount and with a wait on the Hub's other addresses (#785), stays in progress |
| 0.113 | 2026-12-18 | #784 merged: 6.2 records a screen remote installed in one command, in the graphical installer too, in place of the terminal of #756, and stays in progress (a dry run open) |
| 0.114 | 2026-12-18 | #633 merged: 4.4 records the capability `ha_bridge` announced (its legacy web UI dropped for the new app), and stays in progress (the new app's screens for Home Assistant devices open). #785 merged: 6.9 records `rollback_kernel6.py` on 32 MB Hubs, through the overlayfs remount and with a wait on the Hub's other addresses, and stays in progress (no end-to-end test). #793 merged: 6.15 records the screen remotes' watchdog fed on Linux 6.18 when no `remote_ui` starts, and stays in progress |
| 0.115 | 2026-12-18 | Open pull request recorded: 5.17 a Hub's state read over USB or the network with `hng hub status` (#794, milestone M1 of `docs/APP_TOOLS_DESIGN.md`); 5.17 stays in progress |
| 0.116 | 2026-12-18 | Open pull request recorded: 5.17 a Hub's Wi-Fi set and an SSH key installed over USB with `hng hub wifi` and `hng hub ssh-key` (#796, on #794); 5.17 stays in progress. "Where the project stands" records the release of v4.0.0 (2026-12-18) |
| 0.117 | 2026-12-18 | #769 merged: 5.4 records a denser activity bar on wide windows and stays done; 5.7 records a denser button map page on wide windows and stays in progress. Open pull request recorded: 6.15 the flash backup of `install_kernel6.py` read again in blocks after a stalled read, before the switch from stock (#798); 6.15 stays in progress |
| 0.118 | 2026-12-19 | #762 merged: 2.2 records one press per key from a BLE remote, with holds from a timer for remotes that send no repeats, and stays done. #749 merged: 5.7 records the Linux 6.18 switch shown for a remote slot that needs it, and stays in progress. New task 6.20: the firmware on other hardware (issue #720), done (#788, #789, #790). Open pull requests recorded: 4.4 the new app's value editor for Home Assistant sliders and selects (#799), stays in progress; 5.4 a Classic phone home screen (#800), stays done |
| 0.119 | 2026-12-19 | "Where the project stands" records the release of v4.0.1 (2026-12-19) |
| 0.120 | 2026-12-19 | Open pull request recorded: 6.15 a Hub that takes another DHCP address at its first Linux 6.18 boot found again by `install_kernel6.py`, checked against its pinned host key (#806); 6.15 stays in progress |
| 0.121 | 2026-12-19 | Open pull request recorded: 6.2 a Hub that takes another DHCP address after the deploy found again by the verify step of `tools/install_hub.py`, checked against its pinned host key (#810); 6.2 stays in progress |
| 0.122 | 2026-12-19 | Open pull requests recorded: 2.2 a command held on the remote's device pages repeated over RF with press, hold and release, and a hold indicator on the remote's screen (#823), stays done; 2.3 `repeatable` honoured for HTTP, TCP and macro commands that set it (#820) and a command's hold behaviour in the new app's editors (#819), stays done; 5.21 `hng-mcp` with 46 tools in three permission tiers, resources, prompts and live events (#821), stays done; 6.1 plugin programs parked in RAM during an update with little free flash (#822), stays in progress |
| 0.123 | 2026-12-19 | Open pull request recorded: 6.2 Cancel that ends every tool of the install but never cuts a kernel write, and a remote already on the release's Linux 6.18 not written again (#828); 6.2 stays in progress |
| 0.124 | 2026-12-19 | #606 merged: 2.2 records a held IR key that steps once per hold on devices that opt in (`repeatPerHold`), and stays done. #800 merged: 5.4 records the Classic phone home screen and stays done. #828 merged: 6.2 records Cancel that ends every tool of the install but never cuts a kernel write, and a remote already on the release's Linux 6.18 not written again, and stays in progress (a dry run open). #804 merged: 0.13 records six firmware test groups dealt by time and stays done. #813 merged: 6.16 records the recovery of a Pro 2400 kernel that does not start, by loading the normal kernel into RAM, and stays done. Open pull requests recorded: 6.1 a running program's new copy counted in full by the room check (#839), stays in progress; 6.2 a Hub at an address typed in (#837) and the plugins, icons and `/etc/harmony_version` after the install (#838), stays in progress; 6.15 the IR driver of the screen remotes' Linux 6.18 sending queued buffers as one transfer (#836), stays in progress; 6.16 infrared on all seven outputs of a Pro 2400 (#840), stays done |
| 0.125 | 2026-12-19 | Integration pull requests merged (ha-harmony-ng #97, #99, in integration release 1.0.0): 4.5 records the names the user set, an "Actions" device per area and a preview before an export is sent (ha-harmony-ng #97), and the refused-export repair cleared when it no longer applies (ha-harmony-ng #99); ha-harmony-ng #89 is in the released 0.1.17; 4.5 stays in progress (picking a whole Home Assistant device open) |
| 0.126 | 2026-12-19 | Open pull request recorded: 6.2 the Hub and remote deploy steps working with older OpenSSH clients without the `scp -O` option, such as macOS Monterey's (#846); 6.2 stays in progress |
| 0.127 | 2026-12-19 | #846 merged: 6.2 records the Hub and remote deploy steps working with older OpenSSH clients without the `scp -O` option, and stays in progress (a dry run open). Integration pull request merged: 4.8 records the Hub's devices fetched again after an export even when another event follows at once (ha-harmony-ng #102, in integration release 1.0.1), names release 0.1.17 as released, and stays done |
| 0.128 | 2026-12-20 | #839 merged: 6.1 records a running program's new copy counted in full by the room check, and stays in progress (automatic roll back of a Hub update open). #837 and #838 merged: 6.2 records a Hub at an address typed in, and the plugins, icons and `/etc/harmony_version` after the install (#838 not yet tested on hardware), and stays in progress (a dry run open). #836 merged: 6.15 records the IR driver of the screen remotes' Linux 6.18 sending queued buffers as one transfer, and stays in progress. #840 merged: 6.16 records infrared on all seven outputs of a Pro 2400, and stays done. Open pull requests recorded: 5.6 a control panel built from an IR device's commands, with device shortcuts on the Remote tab (#853), stays done; 6.16 the seven outputs in the add device wizard and a test pulse per output on the System page (#850), stays done |
| 0.129 | 2026-12-20 | Open pull request recorded: 6.17 all six key slots of a Smart Keyboard report read, so a single key press is not taken as a release (#855); 6.17 stays done |
| 0.130 | 2026-12-20 | Open pull requests recorded: 4.4 a save that keeps a select option the current catalog does not offer, the option still checked at each press (#859), stays in progress; 5.21 `hng-mcp` split into three pull requests: 32 tools in two permission tiers (#821), Tier 3 admin authoring tools (#860), live events, resources, prompts and `hng-mcp init` (#861), stays done |
| 0.131 | 2026-12-20 | Open pull requests recorded: 6.18 the simulator's build, render, hit-test and live hot-swap iteration loop with live swipe preview (#864) and UI review tools on top of it (#865, draft, on #864), stays done |
| 0.132 | 2026-12-20 | #771 merged: 2.14 records key layers for a Bluetooth remote, on the Hub and the new app's Bluetooth remote page, and stays done. #816 merged: 6.19 records Aurora, Dusk and Tide sharing the Original theme's fonts and icons (`palette_of` and `assets`), with the remote's update size checked against the RF limit, and stays done (#742 open). Open pull request recorded: 5.6 custom icon management with an opt-in online icon catalog search and limits for icons on USB storage (#868, draft), stays done |
