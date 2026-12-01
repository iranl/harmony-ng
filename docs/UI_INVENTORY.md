# Legacy UI inventory

What the legacy web UI (`android-app/`) does, screen by screen, and whether `frontend/` has it.
It is the parity checklist of roadmap phase 5 (discussion #314): the legacy UI stays the default
until the new app has every function listed here (task 5.10), then both old UIs are retired.

- Compiled from `main` at `bd0b4b1e` (2026-12-01): `android-app/index.html` and every module under
  `android-app/src/`, compared with `frontend/src/`. Two independent passes were made and merged;
  each point where they disagreed was checked in the code.
- Then checked live on a Hub running v3.1.2 (`f4947a4`, served legacy UI): every screen, editor
  and settings sheet opened and closed without saving or sending anything. What the Hub showed
  matched this list; the few differences came from commits after that build.
- **Target** gives the screen of [`UI_DESIGN.md`](UI_DESIGN.md) (section 6.3 and 7) where the
  function lands.
- **`frontend/`**: ✅ has it, 🟡 has part of it (the note says what is missing), ❌ does not have
  it. `frontend/` gets no more changes; the column says which of its modules can be carried over.
- **New app**: ticked when the new app has the function. Update the box in the PR that adds it.
- Source paths are relative to `android-app/src/` unless they start with `index.html`.

## Contents

1. [Summary](#1-summary)
2. [App shell](#2-app-shell)
3. [Remote tab (running activity)](#3-remote-tab-running-activity)
4. [Devices tab (device remotes)](#4-devices-tab-device-remotes)
5. [Dashboard](#5-dashboard)
6. [Activities setup](#6-activities-setup)
7. [Devices setup (Device Studio)](#7-devices-setup-device-studio)
8. [Bluetooth settings and hosts](#8-bluetooth-settings-and-hosts)
9. [Bluetooth keyboard and macros](#9-bluetooth-keyboard-and-macros)
10. [Bluetooth remote (Homatics B25)](#10-bluetooth-remote-homatics-b25)
11. [Harmony RF remote](#11-harmony-rf-remote)
12. [MQTT and Home Assistant](#12-mqtt-and-home-assistant)
13. [Network](#13-network)
14. [Backup and restore](#14-backup-and-restore)
15. [Plugins and marketplace](#15-plugins-and-marketplace)
16. [System](#16-system)
17. [Hub management](#17-hub-management)
18. [Shared dialogs](#18-shared-dialogs)
19. [Background behaviour](#19-background-behaviour)
20. [API calls only the legacy UI makes](#20-api-calls-only-the-legacy-ui-makes)
21. [Only in `frontend/`](#21-only-in-frontend)
22. [Known bugs](#22-known-bugs)
23. [Dead code](#23-dead-code)

## 1. Summary

| Area | Legacy source | `frontend/` | Main gaps in `frontend/` |
|---|---|---|---|
| App shell, banners, live state | `index.html` header, `app/app_core.js`, `app/app_activities_state.js` | 🟡 | update banner, pending-push banner, Hub offline banner, side drawer, role restrictions |
| Remote tab | `app/app_activities_view.js`, `remote/*` | 🟡 | hold to repeat, style of a grid button, layout saved to the Hub, no-Hub and offline cards, media keys, touchpad gestures |
| Devices tab | `app/app_devices_studio.js` (`renderControlView`) | 🟡 | keypad, command search |
| Dashboard | `index.html` `#view-overview`, `loadDashboard` | 🟡 | moved into System; no shortcut cards |
| Activities setup | `app/app_activities_*.js` | 🟡 | Run and Turn off on the cards, display order, power order of devices, Switched step, turn-off test, transition simulator |
| Device Studio | `app/app_devices_studio.js`, `app/app_devices_irdb.js`, `app/app_harmony_search.js` | 🟡 | BT, MQTT, HTTP/TCP and combined devices, templates, timings, power sequences, BT reconnect, community databases, command edit |
| Bluetooth hosts | `app/app_bluetooth.js`, `app/bt_*.js` | 🟡 | link a host to a device, diagnostics log, Hub Bluetooth name |
| BT keyboard and macros | `app/app_bluetooth.js`, `remote/engine_bt_input.js` | 🟡 | F1 to F12 and modifier keys, media keys, macro scripts, saved macros |
| BT remote (B25) | `app/app_remotes_b25.js` | 🟡 | read only: no pairing, no mapping edit, no presets |
| Harmony RF remote | `app/app_remotes_rf.js`, `app/app_remotes_screen.js` | 🟡 | remote settings, pull config, per-slot OTA and status, sequence and script actions, screen buttons, presets |
| MQTT and Home Assistant | `app/app_settings_system.js` | ✅ | topics reference card |
| Network | `app/app_settings_system.js` | 🟡 | static IP, Wi-Fi test, hidden and open networks, diagnostics |
| Backup | `app/app_settings_system.js` | 🟡 | only full bundle, activities, devices, remotes; restore picks no type |
| Plugins | `app/app_plugins.js` | 🟡 | start and stop, pull files, add device from a plugin |
| System | `app/app_settings_system.js`, `app/app_hubs_network.js`, `app/app_remotes_rf.js` | 🟡 | Hub name, time zone, NTP, debug log, update install, channels, dev builds, revert to stock, HA rediscover |
| Users and access | `app/app_auth_users.js` | ✅ | |
| Hub management | `app/app_hubs_network.js` | 🟡 | network scan, login per Hub |
| Icons | `app/app_icons_picker.js`, `icon-cache.js` | 🟡 | custom icon upload, icon pack cache |

## 2. App shell

### 2.1 Header and navigation

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Three bottom tabs: Activities (running remote), Devices, Settings | `index.html` `.app-nav-tabs` | ✅ Remote, Devices, Setup | 6.2 four tabs | ☐ |
| Side drawer listing every section with a subtitle (15 entries) | `index.html` `#appDrawer` | ❌ setup menu instead | 6.2, Settings list | ☐ |
| "Back to Settings" button on every setup page | `index.html` each `view-panel` | ✅ | 6.2 sub-page top bar | ☐ |
| Language picker in the header and in the drawer (EN, DE, FR, NL, ES, IT), saved in `localStorage` | `index.html` `#langSelect`, `i18n.js` | ✅ | 13, Settings | ☐ |
| Hub status pill: name of the active Hub, online dot; in the native app a tap opens Hub management | `index.html` `#hubStatusPill`, `app/app_events_nav.js` | 🟡 `components/status-pill.js`, no tap action | 6.2 dot next to title | ☐ |
| Account button: user name and Logout, shown when sign-in is on | `index.html` `#btnAuthSession`, `app/app_auth_users.js` | ✅ in Users | 7.7 | ☐ |
| User role badge in the header (`admin` or `user`) | `applyRoleRestrictions` | ❌ | 7.6 | ☐ |
| Layout switches on window width (mobile tabs, desktop columns) | `css/*.css` | ✅ | 6.1 | ☐ |

### 2.2 Banners and overlays (above every view)

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Activity banner: activities to switch to, Power Off button | `index.html` `#activityBanner`, `updateActivityBanner` | ✅ | 7.1 to 7.3 state strip | ☐ |
| Transition card: name, step N of M, progress bar while an activity starts or stops | `#bannerTransitionCard` | ✅ `components/progress-banner.js`, with Cancel | 7.2 | ☐ |
| Hub update overlay: blocks the UI while the Hub installs an update and restarts | `#hubUpdatingOverlay`, `showUpdatingOverlay` | ❌ | 9, 10.2 | ☐ |
| Update banner: new Hub release, "Update Hub", kernel update notice, next major dismissed per version | `#hubUpdateBanner`, `checkBanners` | ❌ | 9 | ☐ |
| Pending push banner: Hub config changed, list of pending changes per slot, "Push to Remote" | `#remoteSyncPendingBanner`, `checkBanners` | ❌ | 9 | ☐ |
| RF OTA banner: firmware sent to a remote, percent and bar | `#rfOtaTopBanner` | 🟡 only on the RF remote page | 9 | ☐ |
| Dry-run banner: IR and MQTT sends are dropped, "Disable Dry-Run" | `#hubDryRunBanner` | ✅ `main.js` | 9 | ☐ |
| Hub offline banner: reconnecting, "Retry Connection" with spinner | `#hubOfflineBanner`, `setHubStatus` | 🟡 status pill only | 9, 10.3 | ☐ |
| Toasts | `#toastContainer`, `app/app_icons_ui.js` | ✅ `components/toast.js` | 8 | ☐ |

### 2.3 Platform (Capacitor)

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Native app detection (`Capacitor.isNativePlatform`): native-only cards and the Hubs page | `app/app_core.js`, `data-native-only` | ✅ | 15 | ☐ |
| Haptic tap on remote buttons | `remote/engine_base.js` (`@capacitor/haptics`) | ✅ | 15 | ☐ |
| Settings kept in Capacitor Preferences on Android, `localStorage` in a browser | `storage.js` | ✅ `storage.js` | 15 | ☐ |
| Status bar colour | `@capacitor/status-bar`, `theme-color` meta | 🟡 meta only | 15 | ☐ |
| App too old for the Hub (`/health` `min_app_version`): modal with Reload, Clear cache, Continue anyway | `showOutdatedAppModal` | ❌ | 15 | ☐ |

## 3. Remote tab (running activity)

Legacy: `#view-activity-remote`, `renderActivityRemote`, the remote engine in `remote/`.
`frontend/`: `views/remote.js`, `remote/engine.js`, `remote/bt-input.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| No Hub configured: card with "Scan Network" and "Manage Hubs" | `renderActivityRemote` | ❌ | 7.7 | ☐ |
| Hub unreachable: card with "Retry Connection" | `renderActivityRemote` | ❌ | 10.3 | ☐ |
| Nothing running: one Start button per activity, with its icon | `renderActivityRemote` | ✅ activity chips in the selector bar | 7.1 | ☐ |
| Header: activity name and icon | `remote/engine_base.js` `render` | ✅ | 7.3 | ☐ |
| Sub-tabs: Remote, Commands, Keypad, Keyboard, Mouse (the last two only with a Bluetooth device in the activity) | `engine_base.js` | ✅ Remote, Commands, Keypad, BT input | 7.3 | ☐ |
| Remote grid: 40 slots, default layout made from the activity's devices (navigation, volume, channel, transport, numbers) | `engine_base.js` `generateDefaultLayout`, `engine_views.js` `renderRemoteGrid` | ✅ | 7.3 | ☐ |
| Edit mode (pencil): tap a slot to add or change a button | `toggleEditMode`, `openSlotEditorModal` | ✅ | 7.3, 7.4 buttons editor | ☐ |
| Slot editor: device, command, label | `openSlotEditorModal` | ✅ | 7.4 | ☐ |
| Slot editor: style (primary, accent, warning, danger, dark) | `openSlotEditorModal` `editBtnVariant` | ❌ | 7.4 | ☐ |
| Slot editor: hold-repeat (auto, on, off) | `openSlotEditorModal` `editBtnHoldRepeat` | ❌ | 7.4 | ☐ |
| Clear a slot | `openSlotEditorModal` | ✅ | 7.4 | ☐ |
| Save the layout to the Hub, restore the Hub's layout, reset to the default layout | `saveCurrentLayoutToHub`, `restoreLayoutFromHub`, `resetCurrentLayout` (`/api/ui-remote-layout`) | ❌ kept on the device only | 7.4 | ☐ |
| A saved layout is cleaned of buttons whose device or command no longer exists | `sanitizeGrid`, `loadLayout` | ❌ | 7.3 | ☐ |
| Hold to repeat: a held volume or channel key repeats; tap vs hold sent to the Hub | `attachHoldToRepeat`, `isRepeatableCommand` | ❌ tap only | 10.1 | ☐ |
| Commands: every command of the activity's devices, grouped by device, with search | `renderAllCommandsView` | ✅ | 7.3 More keys | ☐ |
| Keypad: 0 to 9, dash, enter, with a device picker when several devices have numbers | `renderKeypadView` | ✅ | 7.3 | ☐ |
| Keyboard: virtual keyboard, navigation (D-pad, OK, Back, Home, Menu), media keys, quick shortcuts (previous, next track), text box, Release all | `engine_bt_input.js` `renderKeyboardView` | 🟡 letters, numbers, Esc, Tab, Caps, Shift, Space, Enter, Backspace, navigation, text, Release all; no media keys, no shortcuts | 7.3 | ☐ |
| Hold to repeat on keyboard keys | `engine_bt_input.js` (`attachHoldToRepeat`) | ❌ | 7.3 | ☐ |
| A key the Bluetooth host does not take falls back to the device's IR command of the same name | `engine_bt_input.js` `sendKey` | ❌ | 7.3 | ☐ |
| Mouse: touchpad with tap to click, scroll zone, left, middle, right click, wheel, speed (saved) | `engine_bt_input.js` `renderMouseView` | 🟡 drag, left and right click only | 7.3 | ☐ |
| Bluetooth target picker (which paired host gets keys) | `engine_bt_input.js` | ✅ | 7.3 | ☐ |
| Power Off from the banner | `#btnBannerPowerOff`, `stopActivity` | ✅ | 7.3 | ☐ |

## 4. Devices tab (device remotes)

Legacy: `#view-control`, `renderControlView`. `frontend/`: `views/devices.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Device picker; the same remote engine with scope `device` | `renderControlView` | ✅ list, then the device | 7.5 | ☐ |
| Devices with "Hide in Devices tab" left out; message when all are hidden or none exist | `renderControlView` | ✅ | 7.5 | ☐ |
| Remote, Commands, Keypad, Keyboard, Mouse for the device | `remote/engine_*.js` | 🟡 Remote, Commands, BT input; no Keypad, no search in Commands | 7.5 | ☐ |

## 5. Dashboard

Legacy: `#view-overview` (the Settings tab), `loadDashboard`. `frontend/`: part of `views/setup/system.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Firmware version | `#dashFirmwareVal` | ✅ System | 7.6 System | ☐ |
| Uptime | `#dashUptimeVal` | ✅ System | 7.6 | ☐ |
| MQTT state and broker | `#dashMqttBadge`, `#dashMqttBrokerPreview` | ✅ MQTT page | 7.6 | ☐ |
| Number of devices and commands | `#dashInventoryVal`, `#dashCommandsVal` | 🟡 devices count only | 7.6 | ☐ |
| Running activity, name and id | `#dashActiveActName` | ✅ Remote tab | 7.3 | ☐ |
| Flash storage: free, used, data cache; refresh | `#dashFlashVal`, `refreshDiskSpace` | ✅ System | 7.6 | ☐ |
| Software update state | `#dashUpdateBadge` | 🟡 check only | 7.6 | ☐ |
| Shortcut cards to every setup page, with live badges (RF state, BLE remote, BT host, keyboard, MQTT, IP, plugins count, disk, active Hub) | `index.html` `#view-overview` | 🟡 setup menu without badges | 7.6 Settings list | ☐ |

## 6. Activities setup

Legacy: `#view-activities`, `app/app_activities_view.js`, `app/app_activities_editor.js`,
`app/app_activities_sim.js`. `frontend/`: `views/setup/activities.js`, `components/sequence-editor.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Current Hub state card: running activity, status badge | `#actCurrentBanner` | ❌ | 7.4 | ☐ |
| List of activities, Refresh, "+ New Activity" | `loadActivitiesView` | ✅ | 7.4 | ☐ |
| Activity cards: icon, name, status (running, standby), number of turn-on and turn-off steps, participating devices | `loadActivitiesView` | 🟡 icon, name, device count | 7.4 | ☐ |
| Run or Turn off button on each card | `loadActivitiesView` | ❌ start from the Remote tab only | 7.4 | ☐ |
| Power Off entry in the list. Its Turn off button calls `stopCurrentActivity`, which does not exist, so it fails in the legacy UI | `loadActivitiesView` | ❌ | 7.4 | ☐ |
| Change the icon from the card, saved at once | `loadActivitiesView` (`.btn-act-icon`) | ❌ in the editor only | 7.4 | ☐ |
| Editor in three tabs (profile, turn-on, turn-off) | `#actEditTabsNav` | 🟡 one page | 7.4 editor | ☐ |
| Editor tab 1: name, display order (0 to 99), icon (list of 28 and full picker) | `openActivityEditor` | 🟡 no display order | 7.4 editor | ☐ |
| Editor tab 1: participating devices with power order (earlier, later, remove) | `openActivityEditor` | 🟡 devices without order | 7.4 | ☐ |
| Editor tab 2 and 3: turn-on and turn-off sequences | `renderSequenceList` | ✅ | 7.4 | ☐ |
| Step types: command (tap or hold, hold seconds), delay (ms), Switched (marks the activity started early, the rest runs in the background) | `addSequenceStep` | 🟡 no Switched step | 7.4 | ☐ |
| Move a step up or down, delete a step | `addSequenceStep` | ✅ | 7.4 | ☐ |
| Test Live for the turn-on and the turn-off sequence (runs the steps on the Hub) | `testLiveSequence` (`/api/activity-test-sequence`) | 🟡 turn-on sequence only | 7.4 | ☐ |
| Reads sequences stored as text lines (`Delay\|...`, `Switched`, `IRCommand\|<device>\|<command>`) | `openActivityEditor` | ❌ typed steps only | 7.4 | ☐ |
| Save, Cancel, Delete with confirmation | `saveCurrentActivity`, `deleteCurrentActivity` | ✅ | 7.4 | ☐ |
| Transition simulator: pick from and to, shows the phases (exit, power off, power on, warm-up, enter, switch point), deferred tail, timeline and step count | `simulateActivityTransition` | ❌ | 7.4 | ☐ |
| Hidden for the `user` role: New, Edit, icon buttons | `applyRoleRestrictions` | ❌ | 7.6 users | ☐ |

## 7. Devices setup (Device Studio)

Legacy: `#view-ir`, `app/app_devices_studio.js`, `app/app_devices_irdb.js`,
`app/app_harmony_search.js`, `app/app_icons_picker.js`, `device_templates.js`, `irdb.js`.
`frontend/`: `views/setup/devices-studio.js`, `views/setup/harmony-search.js`,
`views/setup/plugin-fields.js`, `views/setup/plugin-pairing.js`, `utils/irdb.js`.

### 7.1 Creating a device

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| New device: name, type (IR, BT, MQTT, HTTP, TCP, Combined, plugin types), manufacturer, model, icon (24 types and full picker) | `#studioNewDeviceBox`, `submitNewDeviceProfile` | 🟡 IR and plugin types only | 7.5 add device | ☐ |
| Combined device: tick the transports (IR, BT, HTTP, TCP, MQTT, plugin) and pick the plugin | `#newDeviceTransportsWrap`, `submitNewCombinedDevice` | ❌ | 7.5 | ☐ |
| Plugin type not installed: offer to install it first | `ensurePluginInstalled` | ❌ | 7.5 | ☐ |
| Plugin device that needs pairing (TV PIN, listen mode) | `handleDeviceTypeChanged`, `openPluginPairingModal`, `runListenPairing` | ✅ `plugin-pairing.js` | 7.5 | ☐ |
| From template (Denon, Kodi, Sonos, ...): search, pick, fill the fields, transports; installs the plugin it needs | `#tplModal`, `openTemplatePicker`, `createDeviceFromTemplate` | ❌ | 7.5 | ☐ |

### 7.2 Device page

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Device selector, properties line (type, brand, model) | `#manageDeviceSelect`, `updateStudioDeviceView` | ✅ list then device | 7.5 device page | ☐ |
| Mobile segmented nav: Commands, Add / Learn, Device Settings | `#irStudioMobileNav` | ✅ cards | 7.5 | ☐ |
| Edit details: name, type, manufacturer, model | `#devEditConfigBox`, `saveDeviceDetails` | ❌ only icon, visibility and plugin settings can be changed | 7.5 device settings | ☐ |
| Change transports of a combined device; convert a device to combined | `saveDeviceTransports`, `#btnDevConvertCombined` | ❌ | 7.5 | ☐ |
| Icon | `#editDevIcon` | ✅ | 7.5 | ☐ |
| IR timings: inter-device delay, inter-key delay, hold inter-key delay, press min repeats | `#devEditTimingsBox` | ❌ | 7.5 | ☐ |
| Power: power-on delay, keep powered on | `#devEditPowerBox` (`/ir/device-power`) | ❌ | 7.5 | ☐ |
| Power sequences modal: power-on and power-off steps (command, delay) | `#powerSeqModal`, `saveDevicePowerSequences` | ❌ | 7.5 | ☐ |
| Visibility: hide on remote, hide in Devices tab | `#devHideOnRemote`, `#devHideInDevicesTab` | ✅ | 7.5 | ☐ |
| BT auto-reconnect: on or off, duration, delay, trigger command | `#devEditBtReconnectBox` | ❌ | 7.5 | ☐ |
| BT delay auto-detect: sends the power command, times the connection, suggests and applies the delay | `#btDelayCalibrateModal`, `startBtDelayCalibration` | ❌ | 7.5 | ☐ |
| IR blaster assignment (all ports, internal, blaster 1, blaster 2, combinations) | `#curDevPortSelect` | 🟡 four choices, when the device is created only | 7.5 | ☐ |
| BT host of the device: state, connect, disconnect, unpair, pair (keyboard or PS3 profile), link a known host, pairing help | `#curDevBtBox` | ❌ | 7.5 | ☐ |
| Plugin settings of a plugin device | `plugin_fields.js` | ✅ `plugin-fields.js` | 7.5 | ☐ |
| Delete device; "device in use" dialog lists the activities, keys, slots and B25 keys that use it | `#btnDeleteCurrentDevice`, `decision_dialogs.js` | ✅ `components/hub-decisions.js` | 7.5 | ☐ |
| Link to the BT HID code reference | `index.html` | ❌ | 7.5 | ☐ |

### 7.3 Commands of a device

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| List with count and filter | `#curDevCmdsWrap`, `renderStudioCommandsList` | 🟡 no filter | 7.5 | ☐ |
| Send, edit, delete a command; locked commands marked | `renderStudioCommandsList` | 🟡 send and delete only | 7.5 | ☐ |
| Edit modal: name, protocol (raw, keycode), payload, repeats (1 to 10), emitter port, test | `#cmdEditModal`, `openCommandEditModal` | ❌ | 7.5 | ☐ |
| Combined device: pick the transport the add and edit panels work on | `#combinedTransportRow` | ❌ | 7.5 | ☐ |

### 7.4 Adding commands

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Learn: capture from a remote (auto, keycode, NEC, raw), shows NEC hex, Harmony code, raw timings; test; save | `#addModeLearn`, `captureIrSignal` | 🟡 capture, test, save without the format choice | 7.5 tools | ☐ |
| Harmony archive: manufacturer then model (datalists), specs card, power commands, target device, select all or none, filter, test blast, import selected | `#harmonySearchPanel`, `setupHarmonyArchiveSearch` | ✅ `harmony-search.js` | 7.5 | ☐ |
| Community databases: Flipper-IRDB, probonopd/irdb, LIRC, SmartIR; search index, load file, preview, import | `#legacyDbSearchPanel`, `app_devices_irdb.js` | ❌ (`utils/irdb.js` is there, no screen) | 7.5 | ☐ |
| Pronto hex or raw paste: blast, save | `#addModePaste` | ✅ | 7.5 | ☐ |
| BT standard keys: filtered catalog of HID keys, test on host, add | `#addModeBtPresets`, `renderBtPresetsList` | ❌ | 7.5 | ☐ |
| BT custom HID code or script (`HID:<page>:<usage>`, `BT:SCRIPT:`), quick suggestions, test, save | `#addModeBtCustom` | ❌ | 7.5 | ☐ |
| MQTT command: name, common actions, topic and payload preview, test publish, save | `#addModeMqtt`, `updateMqttTopicPreview` | ❌ | 7.5 | ☐ |
| HTTP or TCP connection: host, port, timeout, TLS (verify, pin, insecure), headers, auth (none, basic, bearer); save, test, forget pinned key | `#addModeNet`, `saveNetConnection`, `forgetNetPin` | ❌ | 7.5 | ☐ |
| HTTP or TCP command: method, path, body, content type, headers; TCP payload as text or hex; placeholders; test, save | `#addModeNet`, `saveNetCommand` | ❌ | 7.5 | ☐ |
| Plugin commands: catalog with filter, add one, add all | `#addModePluginPresets`, `renderPluginPresetsList` | ❌ | 7.5 | ☐ |
| Plugin custom command (`PLUGIN:<id>:<cmd>`), test, save | `#addModePluginCustom` | ❌ | 7.5 | ☐ |

## 8. Bluetooth settings and hosts

Legacy: `#view-bluetooth`, `app/app_bluetooth.js`, `app/bt_pin_dialog.js`, `app/bt_forget.js`.
`frontend/`: `views/setup/bt-hosts.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| BTstack service state, PID, backend; Refresh | `loadBtView` | ✅ | 7.6 Bluetooth | ☐ |
| Connected host name and address, HID link state, physical BLE remote state | `#btStatus*` | ✅ | 7.6 | ☐ |
| Pairing mode: Hub name it shows, target device, profile (keyboard, PS3); start, stop; disconnect all | `toggleBtPairing` | 🟡 no Hub name field, no disconnect all | 7.6 | ☐ |
| PIN entry when the host asks for one | `#btPinBox`, `bt_pin_dialog.js` | ✅ | 7.6 | ☐ |
| Paired hosts: connect, disconnect, forget, assign to a device | `#btDevicesList` | 🟡 no assign | 7.6 | ☐ |
| Diagnostics log with Clear | `#btLog`, `appendBtLog` | ❌ | 7.6 | ☐ |
| Live refresh from `bt_status` events | `onLiveState` | ✅ | 9 | ☐ |

## 9. Bluetooth keyboard and macros

Legacy: `#view-bt-keyboard`, `app/app_bluetooth.js`. `frontend/`: `views/setup/bt-keyboard.js` (links to the Remote tab's BT input).

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Target host picker, Release all | `#btTargetHostSelect`, `#btReleaseAll` | ✅ in the Remote tab | 7.3 | ☐ |
| Full keyboard: Esc, F1 to F12, Ins, Del, numbers, QWERTY, Caps, Shift, Ctrl and other modifiers, Space, Home, End, Page Up, Page Down, Backspace, Enter | `#btKeyboardContainer` | 🟡 no F1 to F12, Ins, Del, Home, End, Page Up, Page Down or modifiers | 7.3 keyboard mode | ☐ |
| D-pad and OK, Back, Home, Menu | `index.html` | ✅ | 7.3 | ☐ |
| Media: volume up and down, mute, play-pause, rewind, forward | `index.html` | ❌ | 7.3 | ☐ |
| Touchpad with speed (3 to 20), ripple, scroll zone, left, middle, right click, wheel, coordinates | `#btMouseContainer`, `setupBtTouchpad` | 🟡 drag, left and right click only | 7.3 | ☐ |
| Type text: send, clear | `sendBtDirectText` | ✅ | 7.3 | ☐ |
| Macro script studio: `TEXT`, `KEY`, `WAIT`, delay between keys, run, stop | `runBtMacroScript` | ❌ | 7.5 tools | ☐ |
| Save a macro as a device command | `saveBtMacroCommand` (`/bt/command`) | ❌ | 7.5 | ☐ |
| Saved BT devices and macros, delete a macro | `renderBtSavedCommands` (`/bt/delete-command`) | ❌ | 7.5 | ☐ |

## 10. Bluetooth remote (Homatics B25)

Legacy: `#view-remotes`, `app/app_remotes_b25.js`. `frontend/`: `views/setup/b25-remote.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Status: paired name, address, state, badge | `updateB25StatusUI` | ✅ | 7.6 Remotes | ☐ |
| Scan BLE remotes, stop scan, pick one, pair, scan log | `scanB25Remote`, `pairB25Remote` | 🟡 scan only, no pair, no stop | 7.6 | ☐ |
| Activity context picker | `#b25ActivitySelect` | ✅ | 7.6 | ☐ |
| Picture of the remote with 37 hotspots (power, input, numbers, colours, assistant keys, D-pad, volume, channel, app keys) | `index.html` `#b25ColVisual` | 🟡 list of keys | 7.6 | ☐ |
| Mapping modal: unmapped, device command, start activity, stop activity; clear, apply | `#b25BtnModal`, `applyB25Mapping` | ❌ read only | 7.6 | ☐ |
| Save all mappings | `saveAllB25Mappings` (`/api/remote-mapping-save`) | ❌ | 7.6 | ☐ |
| Auto-map from a BT device | `autoMapB25Preset` | ❌ | 7.6 | ☐ |

## 11. Harmony RF remote

Legacy: `#view-rf-remote`, `app/app_remotes_rf.js`, `app/app_remotes_screen.js`.
`frontend/`: `views/setup/remote.js`, `views/setup/remote-buttons.js`.

### 11.1 Receiver, slots, pairing, firmware

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| RF service off: warning with "Enable RF service" | `#rfDisabledBanner` | ❌ | 7.6 Remotes | ☐ |
| Receiver: firmware, Hub RF address, pairing state | `refreshRfStatus` | ✅ | 7.6 | ☐ |
| One card per slot (six slots): product, firmware, config version, RF address, battery (percent, millivolts, charging), in sync or not | `renderRfSlotCard`, `syncRfSlotCards` | 🟡 no versions, battery, sync state | 7.6 | ☐ |
| Per slot: pair, unpair, remote settings, pull config, refresh | `#rfSlotCardTpl` | 🟡 pair and unpair only | 7.6 | ☐ |
| Cancel pairing, unpair all, refresh all | `#rfStopPairBtn`, `#rfUnpairBtn`, `#rfRefreshBtn` | 🟡 no unpair all | 7.6 | ☐ |
| Firmware update over RF per slot, with progress, abort, locks during OTA | `startRemoteOta` | 🟡 one button, no per-slot progress | 7.6 | ☐ |
| Pull config from a remote | `pullConfigFromRemote` (`/api/rf/pull-config`) | ❌ | 7.6 | ☐ |
| Push config to the remote | `pushConfigToRemote` | ✅ | 7.6 | ☐ |

### 11.2 Remote settings (per slot)

`#rfConfigModal`, `openRfConfigModal`, `saveRfConfig` (`/api/rf/remote-config`).

| Function | `frontend/` | Target | New app |
|---|---|---|---|
| Remote language | ❌ | 7.6 | ☐ |
| Confirm activity switch | ❌ | 7.6 | ☐ |
| Headless mode (no screen), with two confirmations | ❌ | 7.6 | ☐ |
| Display brightness (1 to 5) | ❌ | 7.6 | ☐ |
| Screen timeout (10 to 120 s) | ❌ | 7.6 | ☐ |
| Button backlight (off, on, auto) | ❌ | 7.6 | ☐ |
| Night start and end hours | ❌ | 7.6 | ☐ |
| Home layout (theme, list, grid, carousel) | ✅ | 7.6 | ☐ |
| Touchscreen on or off, capacitive buttons, touch sensitivity (1 to 3) | ❌ | 7.6 | ☐ |
| Physical button navigation | ✅ | 7.6 | ☐ |
| Motion (gyro) wake | ❌ | 7.6 | ☐ |
| Power debug log | ❌ | 7.6 | ☐ |
| Theme | ✅ (not in legacy) | 7.6 | ☐ |

### 11.3 Button map

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| No remote paired: message | `#rfNoRemotesPairedMsg` | ✅ | 7.6 | ☐ |
| Slot switcher | `#rfRemoteSlotSelectorBar`, `switchRemoteSlot` | ✅ | 7.6 | ☐ |
| Scope: activity or device; activity picker (with Off / idle defaults); device picker | `#remoteActivitySelectCard` | ✅ | 7.4 button maps | ☐ |
| Copy the mappings of another slot | `copySlotMappings` | ✅ | 7.6 | ☐ |
| Save all to the Hub; push to the remote | `saveAllRemoteMappings`, `pushRemoteConfiguration` | ✅ | 7.4 | ☐ |
| Touch remote picture with hotspots: Off, transport, Exit, Menu, volume, D-pad, channel, Mute, Back, DVR, Guide, Info, colours, home-automation keys | `#remoteShell` | ✅ drawn by the remote renderer | 7.4 | ☐ |
| Screen preview drawn by the remote's own code (wasm) | `updateRemoteScreenCanvas` | ✅ `remote/remote-renderer.js` | 7.4 | ☐ |
| Companion and Smart Control picture (activity keys, playback, numbers) | `#companionRemoteShell` | ✅ | 7.4 | ☐ |
| Number pad page of touch remotes | `#remoteNumpadPanel` | ✅ | 7.4 | ☐ |
| Screen view bar: Activities, Buttons, Devices | `#remoteScreenViewBar` | ✅ | 7.4 | ☐ |
| Capacitive keys reserved for physical navigation | `selectRemoteButton` | ✅ | 7.4 | ☐ |
| Mapping modal actions: none, command, start activity, stop activity, help | `#remoteBtnModal` | ✅ | 7.4 | ☐ |
| Mapping modal actions: sequence, script (`KEY ...`) | `#remoteSequenceFields`, `#remoteScriptFields` | ❌ | 7.4 | ☐ |
| On-screen touch buttons per activity or device: add, label, icon, move, remove | `renderRemoteScreenButtons`, `addRemoteScreenButton` | ❌ | 7.4 | ☐ |
| Preset: map navigation and volume from a device | `autoMapRemotePreset` | 🟡 number pad auto-map only | 7.4 | ☐ |
| Preset: map the number keys from a device | `autoMapRemoteNumbers` | ✅ | 7.4 | ☐ |

## 12. MQTT and Home Assistant

Legacy: `#view-mqtt`, `app/app_settings_system.js`. `frontend/`: `views/setup/mqtt.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Broker: enabled, host, port, user, password (blank keeps it), base topic, client id, discovery prefix, HA discovery; status badge | `#mqttForm`, `saveMqttSettings` | 🟡 no enabled switch, no client id | 7.6 Integrations | ☐ |
| Supported topics reference (send command, channel, sync, activity, config, state) | `#mqttTopicsGuide` | ❌ | 7.6 | ☐ |
| `scripts.yaml` example for `harmony_send_command` | `index.html` | ✅ | 7.6 | ☐ |
| Action builder: device, commands queue (move, remove, clear), delay, hold, repeats, indent, device id; YAML preview, copy, test on the Hub | `#haActionBuilderCard` | ✅ | 7.6 | ☐ |
| Live status from `mqtt_status` events | `onLiveState` | ✅ | 9 | ☐ |

## 13. Network

Legacy: `#view-network`, `app/app_settings_system.js`. `frontend/`: `views/setup/network.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Status: connection, interface, IP, mask, gateway, MAC, USB mode, Ethernet adapter, Wi-Fi | `renderNetworkStatus` | 🟡 IP, type, interface, MAC | 7.6 Network | ☐ |
| `ifconfig` output and routes | `#netIfconfigPre`, `#sysNetInfoPre` | ❌ | 7.6 | ☐ |
| Ethernet: DHCP or static (IP, mask, gateway, DNS) | `#ethernetForm` | ❌ DHCP only | 7.6 | ☐ |
| USB Wi-Fi setup and USB Wi-Fi adapter switches, adapter state | `#usbWifiSetupToggle`, `#usbWifiAdapterToggle` | ✅ | 7.6 | ☐ |
| Save, Save and apply, Save and reboot (Ethernet and Wi-Fi) | `saveEthernetConfig`, `saveWifiConfig` | 🟡 one action | 7.6 | ☐ |
| Wi-Fi scan with signal strength | `scanWifiNetworks` | ✅ | 7.6 | ☐ |
| Wi-Fi: SSID, password (keep current), hidden, open network | `#wifiForm` | 🟡 no hidden, open, keep | 7.6 | ☐ |
| Test a Wi-Fi network before switching | `testWifiConfig` (`/api/wifi-test`) | ❌ | 7.6 | ☐ |
| Test-before-switch on save, new address message | `saveWifiConfig` | ✅ | 7.6 | ☐ |
| Fallback networks, forget one | `renderWifiFallbacks`, `forgetWifiNetwork` | ✅ | 7.6 | ☐ |

## 14. Backup and restore

Legacy: `#view-backup`, `app/app_settings_system.js`. `frontend/`: `views/setup/backup.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Download: full bundle, activities, devices, MQTT, Ethernet, Bluetooth, BT remote map, web UI auth, Hub id | `exportBackupItem` | 🟡 bundle, activities, devices; its "Export Remotes" fails (section 22) | 7.6 Backup | ☐ |
| Restore: type (bundle, activities, devices, mqtt, wifi, ethernet, bluetooth, remote-mapping, auth, hub_id), file or pasted text | `#backupImportForm` | 🟡 file or text, no type | 7.6 | ☐ |
| Restore network settings too (off by default), with a warning | `#restoreNetworkCheckbox` | ❌ | 7.6 | ☐ |

## 15. Plugins and marketplace

Legacy: `#view-plugins`, `app/app_plugins.js`. `frontend/`: `views/setup/plugins.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Installed: Hub storage bar, status (running, stopped, disabled), enable, start, stop, restart, uninstall | `renderInstalledPlugins` | 🟡 no start, no stop | 7.6 Plugins | ☐ |
| Pull a plugin's files again | `renderInstalledPlugins` (`/api/plugins/pull`) | ❌ | 7.6 | ☐ |
| "Add device" and "Pair with TV" from a plugin card | `renderInstalledPlugins`, `openAddDeviceForPlugin` | ❌ | 7.6, 7.5 | ☐ |
| Marketplace: catalog, supported devices, install, installed mark | `renderMarketplaceCatalog` | ✅ plus update and docs | 7.6 | ☐ |
| Install through the browser when the Hub cannot download (fallback) | `installPluginWithFallback` | ✅ | 7.6 | ☐ |
| Upload an archive; install a dev plugin from a URL | `handlePluginArchiveUpload`, `bindPluginEvents` | ✅ | 7.6 | ☐ |
| Repositories: add by URL, remove | `renderRepositories` | ✅ | 7.6 | ☐ |

## 16. System

Legacy: `#view-system`, `app/app_settings_system.js`, `app/app_hubs_network.js`,
`app/app_remotes_rf.js` (update channel), `app/app_auth_users.js`, `dev_builds.js`, `icon-cache.js`.
`frontend/`: `views/setup/system.js`, `views/setup/users.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Hub name | `#hubCustomNameInput` | ❌ | 7.6 System | ☐ |
| NTP server, time zone (60 zones and auto-detect) | `#hubNtpServerInput`, `#hubTimezoneSelect` | ❌ | 7.6 | ☐ |
| Front LED (green, amber, red, off) | `#hubLedModeSelect` | ✅ | 7.6 | ☐ |
| mDNS discovery (`_harmony-ng._tcp`), legacy protocol | `#hubMdnsEnabled`, `#hubLegacyEnabled` | ✅ | 7.6 | ☐ |
| RF and Bluetooth services: state, enable, disable with confirmation | `toggleRfService`, `toggleBtService` | ✅ | 7.6 | ☐ |
| Logs: source (daemon, btstack, rf, network, system), refresh, auto-refresh every 3 s | `refreshLogs` | 🟡 no auto-refresh | 7.6 | ☐ |
| System info: kernel, firmware, uptime, load, memory | `refreshSystemInfo` | ✅ | 7.6 | ☐ |
| Verbose debug logging | `#systemDebugForm` | ❌ | 7.6 | ☐ |
| Sign-in on or off; admin user and password | `#systemAuthForm`, `saveWebUiAuth` | 🟡 no on or off switch, no admin edit | 7.6 Users | ☐ |
| Users (non-admin): list, add, delete | `loadUserAccounts`, `addNonAdminUser` | ✅ with role | 7.6 | ☐ |
| Personal access tokens: list, create (name, role), copy once, revoke | `loadPersonalAccessTokens`, `createPersonalAccessToken` | ✅ | 7.6 | ☐ |
| Log out asks for confirmation, then opens the sign-in dialog | `initAuthUI` | 🟡 no confirmation; the page reloads | 7.7 | ☐ |
| Update mirror URL and GitHub token | `#updateRepo`, `#updateToken` | 🟡 mirror only | 7.6 | ☐ |
| Update channel (stable, beta, nightly, dev) with warnings | `changeUpdateChannel` (`/api/update-channel`) | ❌ | 7.6 | ☐ |
| Development builds: list, choose, refresh, installed build notice | `loadDevBuilds`, `chooseDevBuild` | 🟡 shows the installed build | 7.6 | ☐ |
| Check updates, show versions (Hub, web UI, daemon, commit, build, remotes) | `checkSoftwareUpdate`, `showSoftwareVersions` | 🟡 check only | 7.6 | ☐ |
| Install update, follow it, reconnect after the restart | `installSoftwareUpdate`, `watchHubUpdate` | ❌ | 7.6 | ☐ |
| Release-bundle-only notice with link | `showBundleNotice` | ❌ | 7.6 | ☐ |
| Icon pack (native app): cache state, sync from Hub, download OTA, clear | `#cardIconCache`, `icon-cache.js` | 🟡 `icons/cache.js`, no card | 7.6 | ☐ |
| USB storage for icons: state, set up, scan, disable | `refreshUsbStorage` | ✅ | 7.6 | ☐ |
| Trigger Home Assistant rediscovery | `rediscoverMqtt` | ❌ | 7.6 | ☐ |
| Reboot Hub | `rebootHub` | ✅ | 7.6 | ☐ |
| Revert to stock: two steps, type `RESET`, progress | `#factoryResetModal`, `setupFactoryResetModal` | ❌ | 7.6 | ☐ |

## 17. Hub management

Legacy: `#view-hubs` (native app only), `app/app_hubs_network.js`, `app_token.js`.
`frontend/`: `views/setup/hubs.js`.

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Saved Hubs: active mark, connect, edit, delete | `renderHubsList` | 🟡 no edit | 7.6 Hubs | ☐ |
| Scan the local subnet on port 8089, progress, cancel, add found Hubs | `scanNetwork`, `stopNetworkScan`, `detectLocalIp` | ❌ | 7.6, 7.7 | ☐ |
| Add or edit: name, host, port, user and password (optional); test | `openEditHubModal` | 🟡 no user and password | 7.6 | ☐ |
| App token per Hub: signs in once, keeps a token, not the password; revokes it when the Hub is removed | `app_token.js` | ❌ | 7.7 | ☐ |

## 18. Shared dialogs

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Confirm and alert dialogs (Esc closes) | `app/app_icons_ui.js` `showConfirm`, `showAlert` | ✅ `components/confirm.js` | 8 | ☐ |
| Sign-in dialog (user, password, error) | `#loginModalOverlay` | ✅ `components/login-modal.js` | 7.7 | ☐ |
| Icon picker: search 600+ icons, categories (all, custom, activities, devices, home, commands, settings), loads in batches | `#iconPickerModal`, `renderIconPickerGrid` | 🟡 search, uploaded and stock | 8 | ☐ |
| Custom icon: from a URL or a file, name, resize preview, invert, upload and push to remote, delete | `#customIconUploadSection` | ❌ | 8 | ☐ |
| Account check after a switch (accounts or tokens of a removed user) | `decision_dialogs.js` `askToCheck` | ✅ `hub-decisions.js` | 7.6 | ☐ |
| Device in use | `decision_dialogs.js` | ✅ | 7.5 | ☐ |
| Bluetooth PIN dialog | `bt_pin_dialog.js` | ✅ | 7.6 | ☐ |
| Forget a Bluetooth host | `bt_forget.js` | ✅ | 7.6 | ☐ |
| Form limits: user name, password, Wi-Fi passphrase, device delay | `app/form_limits.js` | 🟡 user and Wi-Fi only | 10.3 | ☐ |

## 19. Background behaviour

| Function | Legacy source | `frontend/` | Target | New app |
|---|---|---|---|---|
| Health poll; offline after 3 failures; auto-reconnect timer | `pollHubHealth`, `ensureAutoReconnect` | ✅ `utils/connection.js` | 9 | ☐ |
| Re-check when the app comes back to the foreground | `visibilitychange` | ✅ | 9 | ☐ |
| WebSocket events: `activity_state`, `activity_progress`, `config_changed`, `rf_status`, `bt_status`, `mqtt_status` | `setupWebSocket`, `onLiveState` | ✅ plus `snapshot` | 9 | ☐ |
| Live refresh that waits while a form is being edited | `isEditingIn`, `redrawWhenEditingEnd` | 🟡 | 9 | ☐ |
| Poll the transition when no WebSocket | `pollActivityTransition` | ✅ | 9 | ☐ |
| Redraw on language change, keeping the current choice and unsaved form values | `redrawForLanguage`, `redrawKeepingChoice` | 🟡 rebuilds the view; unsaved values are lost | 13 | ☐ |
| `user` role hides Settings, Network, MQTT, Backup, System, Devices setup, Bluetooth, Remotes, activity editing | `applyRoleRestrictions` | ❌ | 7.6 | ☐ |
| Version check against the online release | `checkOnlineVersions` | ❌ | 9 | ☐ |
| Sign-in state; 401 opens the sign-in dialog | `checkAuthStatus`, `app_token.js` | ✅ | 7.7 | ☐ |

## 20. API calls only the legacy UI makes

Endpoints the legacy UI calls and `frontend/` never does. Each one is a function above that
`frontend/` misses.

| Endpoint | Used for |
|---|---|
| `/api/new-device` | device from a template (7.1) |
| `/api/device-save`, `/api/command-save` | HTTP and TCP devices and commands (7.4) |
| `/api/device-net-test`, `/api/device-net-pin-forget` | HTTP and TCP test, pinned TLS key (7.4) |
| `/api/bt/reconnect` | BT auto-reconnect and delay detection (7.2) |
| `/api/remote-scan-stop` | stop the B25 scan (10) |
| `/api/plugins/pull` | pull a plugin's files (15) |
| `/api/update-channel`, `/api/update-dev-builds` | update channel and development builds (16) |

The `frontend/` API client defines every other call the legacy UI makes (except `runBtScript`),
but no view calls these: `pullRfConfig`, `saveDevicePower`, `saveDeviceMqtt`, `testDeviceMqtt`,
`saveRemoteMappings`, `pairBtRemote`, `unpairBtRemote`, `linkBtDevice`, `saveBtCommand`,
`deleteBtCommand`, `testWifi`, `applyUpdate`, `uploadCustomIcon`, `deleteCustomIcon`,
`getExportUrl`. Its `api/` modules can be carried over as they are.

## 21. Only in `frontend/`

Functions `frontend/` has that the legacy UI does not, to keep in the new app:

| Function | `frontend/` source | Target |
|---|---|---|
| Hash routes per tab and setup page | `router.js` | 6.2 |
| IR Lab: send a list of commands to a device with a delay, abort | `views/setup/ir-lab.js` | 7.5 tools |
| RF link statistics per slot (last seen, frames, acked, retries, NAKs) | `views/setup/remote.js` | 7.6 |
| Remote theme picker | `views/setup/remote-buttons.js` | 7.6 |
| Where a key's binding comes from (this activity, defaults, inherited, same name, fixed), with "use default" and "nothing" modes; unsaved changes and Revert | `views/setup/remote-buttons.js` | 7.4 |
| Cancel a starting activity from the progress banner | `components/progress-banner.js` | 7.2 |
| Plugin update button and docs link in the marketplace | `views/setup/plugins.js` | 7.6 |
| User role chosen when creating a user | `views/setup/users.js` | 7.6 |

## 22. Known bugs

Found while compiling this list. The new app should not copy them.

- **Legacy, Power Off card in the activity list.** Its Turn off button calls
  `this.stopCurrentActivity()` (`app/app_activities_view.js`, `loadActivitiesView`). That
  method exists nowhere in `android-app/`, so the button throws.
- **Legacy, device settings.** Saving a device's details reads `#curDevBtHost`
  (`app/app_events_nav.js`), which `index.html` does not have, so that value is always
  `undefined`.
- **`frontend/`, backup.** "Export Remotes" (`views/setup/backup.js`) asks for
  `/export/remotes`. The Hub has no such target (`payload/source/http_api_backup.c` knows
  `remote-mapping`, `bt_remote_map`, `remote_slotN_map`, `rf_slot_map`, `ui-remote-layout`) and
  answers `404 Export target not found`.

## 23. Dead code

Not reachable in the legacy UI; nothing to port.

- `app/app_lab.js` (Bulk IR test): `switchTab('lab')` still calls `initLabView`, but
  `index.html` has only an empty `#view-lab` and none of the ids its handlers bind to
  (`labRun` and the others). `frontend/`'s IR Lab replaces it.
- The hidden "compatibility elements" in `index.html` (`#irdbDevice`, `#wizardDevice`,
  `#verifyDevice`, `#verifyCommand`, `#wizardTest`, `#irdbPayload`, `#irdbPrefix`, `#irdbFile`,
  `#irdbParsePaste`, `#wizardProtocol`, `#storedDeviceEditor`, `#wizardVerifyStatus`, `#irdbLog`)
  kept for older code paths.
- Handlers for ids `index.html` no longer has: `hubSelectorBtn`, `navItemMore`, `rfPairBtn`
  (the slot cards use `rfPairSlotNBtn`), and the old dashboard's `btnOvSaveMqtt`,
  `btnOvRefreshHub`, `btnOvRebootHub`.
- `cancelActivity` in the API client: no caller in the legacy UI (`frontend/` uses it).
- The drawer target `firmware` in `applyRoleRestrictions` has no view.
