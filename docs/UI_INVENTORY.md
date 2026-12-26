# Legacy UI inventory

What the legacy web UI (`android-app/`) does, screen by screen, and whether the retired v3 UI has it.
It is the parity checklist of roadmap phase 5 (discussion #314): the new app is the default
page of the Hub (#700), and the legacy UI stays at `/index.html` until the new app has every
function listed here (task 5.10); then both old UIs are retired.

## How to use this list

- **ID**: each row has an id that never changes, such as `3.07` (section 3, row 7) or `7.2.05`
  (section 7.2, row 5). A new row is added at the end of its section with the next number; a row
  whose function is removed stays, with its text struck out and a note. PRs, issues and the
  roadmap name rows by id ("adds 7.2.05 and 7.2.06").
- **New app**: ☐ until the new app has the function, then `☑ #<PR>` with the PR that brought it,
  for example `☑ #412`. A row with several parts (such as 14.01) is ticked once the new app has
  every part; until then each PR that brings a part names it in the cell, for example
  `☐ media keys: #412`.
- **Keep the list true until task 5.10**: a PR that adds, changes or removes a function of the
  legacy UI changes its row (or adds one) in the same PR. The UI Inventory check of CI fails a PR
  that changes `android-app/src/` or `android-app/index.html` and not this file. When a PR changes
  no function (a fix, a refactor), its author says so in the PR; a maintainer sets the label
  `no-inventory-change` and re-runs the check.
- **the retired v3 UI**: ✅ has every part of the row, 🟡 has part of it (the cell says what is
  missing), ❌ does not have it. the retired v3 UI gets no more changes; the column says what can be
  carried over from it.
- **Target**: the screen of [`UI_DESIGN.md`](UI_DESIGN.md) where the function lands; a row under
  7.6 Settings names its page (Hub, Remotes, Bluetooth, Integrations, Network, Plugins, Users and
  access, Backup, System, Hubs, App). **`?`** before a target: `UI_DESIGN.md` has no place for
  the function yet; the page given is a proposal.
- **📱**: the function exists only in the native (Capacitor) app, not in the web UI the Hub
  serves.
- Source paths are relative to `android-app/src/` unless they start with `index.html`.

## How it was made

- Compiled from `main` at `bd0b4b1e` and brought up to `5cff7b59` (2026-12-01):
  `android-app/index.html` and every module under `android-app/src/`, compared with
  the retired v3 UI sources. Two independent passes were made and merged; each point where they disagreed
  was checked in the code.
- Brought up to `bcb42221` (2026-12-16) from the diff of every PR merged since `5cff7b59` that
  changed `android-app/`.
- Checked live on a Hub running v3.1.2 (`f4947a4`, legacy UI): every screen, editor and settings
  sheet opened and closed without saving or sending anything. What the Hub showed matched this
  list; the few differences came from commits after that build. The running-activity remote,
  pairing, IR capture, OTA and update were not exercised live.
- Reviewed in #352: every backticked name checked against the code, and the retired v3 UI column
  read again row by row where a row lists several parts.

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
21. [Only in the retired v3 UI](#21-only-in-retired-v3-ui)
22. [Known bugs](#22-known-bugs)
23. [Dead code](#23-dead-code)

## 1. Summary

| Area | Legacy source | the retired v3 UI | Main gaps in the retired v3 UI |
|---|---|---|---|
| App shell, banners, live state | `index.html` header, `app/app_core.js`, `app/app_activities_state.js` | 🟡 | update banner, pending-push banner, Hub offline banner, side drawer, role restrictions |
| Remote tab | `app/app_activities_view.js`, `remote/*` | 🟡 | hold to repeat, style of a grid button, layout saved to the Hub, no-Hub and offline cards, keypad device picker, media keys, touchpad gestures |
| Devices tab | `app/app_devices_studio.js` (`renderControlView`) | 🟡 | keypad, command search |
| Dashboard | `index.html` `#view-overview`, `loadDashboard` | 🟡 | moved into System; no shortcut badges, no cache figures |
| Activities setup | `app/app_activities_*.js` | 🟡 | Run and Turn off on the cards, display order, power order of devices, Switched step, turn-off test, transition simulator |
| Device Studio | `app/app_devices_studio.js`, `app/app_devices_irdb.js`, `app/app_harmony_search.js` | 🟡 | BT, MQTT, HTTP/TCP and combined devices, templates, timings, power sequences, BT reconnect, community databases, command edit, Harmony archive selection and test |
| Bluetooth hosts | `app/app_bluetooth.js`, `app/bt_*.js` | 🟡 | link a host to a device, diagnostics log, Hub Bluetooth name, daemon details |
| BT keyboard and macros | `app/app_bluetooth.js`, `remote/engine_bt_input.js` | 🟡 | host picker, F1 to F12 and modifier keys, media keys, macro scripts, saved macros |
| BT remote (B25) | `app/app_remotes_b25.js` | 🟡 | read only: no status, no pairing, no mapping edit, no presets |
| Harmony RF remote | `app/app_remotes_rf.js`, `app/app_remotes_screen.js` | 🟡 | remote settings, pull config, per-slot OTA and status, sequence and script actions, screen buttons, presets, gesture keys |
| MQTT and Home Assistant | `app/app_settings_system.js` | 🟡 | enabled switch, client id, topics reference card |
| Network | `app/app_settings_system.js` | 🟡 | static IP, Wi-Fi test, hidden and open networks, diagnostics |
| Backup | `app/app_settings_system.js` | 🟡 | only full bundle, activities, devices; restore picks no type |
| Plugins | `app/app_plugins.js` | 🟡 | start and stop, pull files, add device from a plugin |
| System | `app/app_settings_system.js`, `app/app_hubs_network.js`, `app/app_remotes_rf.js` | 🟡 | Hub name, time zone, NTP, debug log, update install, channels, dev builds, revert to stock, HA rediscover, system info details |
| Users and access | `app/app_auth_users.js` | 🟡 | sign-in switch, admin edit, role restrictions |
| Hub management | `app/app_hubs_network.js` | 🟡 | network scan, login per Hub |
| Icons | `app/app_icons_picker.js`, `icon-cache.js` | 🟡 | custom icon upload, icon pack cache |

## 2. App shell

### 2.1 Header and navigation

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 2.1.01 | Three bottom tabs: Activities (running remote), Devices, Settings | `index.html` `.app-nav-tabs` | ✅ Remote, Devices, Setup | 6.2 four tabs | ☑ #378: replaced by the four tabs Remote, Activities, Devices and Settings (UI_DESIGN 6.2) |
| 2.1.02 | Side drawer listing every section with a subtitle (15 entries) | `index.html` `#appDrawer` | ❌ setup menu instead | 6.2, 7.6 Settings list | ☑ #491 (the list), #507 (the status lines): replaced by the Settings list, one row per section with its status line (UI_DESIGN 7.6) |
| 2.1.03 | "Back to Settings" button on every setup page | `index.html` each `view-panel` | ✅ | 6.2 sub-page top bar | ☑ #378: the top bar of every sub-page has Back |
| 2.1.04 | Language picker in the header and in the drawer (EN, DE, FR, NL, ES, IT; NB and NN since #468), saved in `localStorage` | `index.html` `#langSelect`, `i18n.js` | ✅ | 7.6 App | ☑ #631, on Settings, App, not in a header (UI_DESIGN 6.2); "System" follows the browser language; NB and NN: #654 |
| 2.1.05 | Hub status pill: name of the active Hub, online dot; 📱 a tap opens Hub management | `index.html` `#hubStatusPill`, `app/app_events_nav.js` | 🟡 `components/status-pill.js`, no tap action | 6.2 Hub line under the tab titles | ☑ #631: under the title of the four tab screens (Remote, Activities, Devices, Settings), the Hub's name and connection, a link to Settings, Hubs; in every app, not only the native one. A screen with its own subtitle keeps it: the Remote tab shows the line only while loading, out of reach or switching, as its off and unknown screens have their own subtitle and a running activity its own title. Sub-pages show none (UI_DESIGN 6.2). With several Hubs, the line, or the rail on a wide window, has a menu to switch Hubs |
| 2.1.06 | Account button: user name and Logout, shown when sign-in is on | `index.html` `#btnAuthSession`, `app/app_auth_users.js` | 🟡 no header button: user and Log out are in Setup, Users | 7.7, 7.6 Users and access | ☑ #491 |
| 2.1.07 | User role badge in the header (`admin` or `user`) | `applyRoleRestrictions` | ❌ | 7.6 Users and access | ☑ #491 |
| 2.1.08 | Layout switches on window width (mobile tabs, desktop columns) | `css/*.css` | ✅ | 6.1 | ☑ #378 |
| 2.1.09 | Each view has an address (`#<view>`): Back returns to the previous view, a reload reopens it | `switchTab` (`app_activities_state.js`), `popstate` in `app_core.js` | ✅ `router.js` | 6.2 routes | ☑ #378 |
| 2.1.10 | "New app" link in the header to the active Hub's new app (`/app/`), opened in a new tab; hidden while no Hub is chosen | `index.html` `#newAppLink`, `setNewAppLink` (`app/app_activities_state.js`) | ❌ | 7.6 App | ☑ #700, the other way: Settings, App, About links to the legacy web UI (`/index.html`) |

### 2.2 Banners and overlays (above every view)

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 2.2.01 | Activity banner over every view: activities to switch to, Power Off button | `index.html` `#activityBanner`, `updateActivityBanner` | 🟡 activity chips and Power Off in the Remote tab only | 7.1 to 7.3 state strip | ☑ #509; on the Remote tab only, since a tap on a page that configures changed what was running (#997): the Activities page starts and turns off by itself |
| 2.2.02 | Transition card: name, step N of M, progress bar while an activity starts or stops | `#bannerTransitionCard` | 🟡 "Switching activity" with Cancel, no step count or bar | 7.2 | ☑ #509 |
| 2.2.03 | Hub update overlay: blocks the UI while the Hub installs an update and restarts | `#hubUpdatingOverlay`, `showUpdatingOverlay` | ❌ | 9, 10.2 | ☑ #507 |
| 2.2.04 | Update banner: new Hub release, "Update Hub", kernel update notice, next major dismissed per version; shown without a click (the legacy page fetched the latest version on every load, `checkOnlineVersions`) | `#hubUpdateBanner`, `checkBanners`, `checkOnlineVersions` (`app_remotes_rf.js`) | ❌ | 9, 7.6 Updates | ☑ #507; without a click: the Hub checks by itself once a day (setting `auto_update_check`), and the app has it check when it opens and the last check is over a day old or unknown (#920); an admin's banner opens Settings, Updates (#922); an update the Hub went back from by itself is told there and on Updates, and not offered as new |
| 2.2.05 | Pending push banner: Hub config changed, list of pending changes per slot, "Push to Remote" | `#remoteSyncPendingBanner`, `checkBanners` | ❌ | 9 | ☑ #506; names what changed since the last push (devices, activities, buttons and settings of a remote), the first three in the banner and the rest unfolded, when the Hub lists it (`sync_pending_changes`) |
| 2.2.06 | RF OTA banner: firmware sent to a remote, percent and bar | `#rfOtaTopBanner` | ❌ | 9 | ☑ #506 |
| 2.2.07 | Dry-run banner: IR and MQTT sends are dropped, "Disable Dry-Run" | `#hubDryRunBanner` | ✅ `main.js` | 9 | ☑ #500 |
| 2.2.08 | Hub offline banner: reconnecting, "Retry Connection" with spinner | `#hubOfflineBanner`, `setHubStatus` | 🟡 status pill only | 9, 10.3 | ☑ #631: "Connecting to the Hub…" after the grace period; Unreachable with Retry, busy while the Hub is asked again (the banner itself: #378) |
| 2.2.09 | Toasts | `#toastContainer`, `app/app_icons_ui.js` | ✅ `components/toast.js` | 8 | ☑ #376, #502 |
| 2.2.10 | Sleep timer next to Power Off while an activity runs: 15 min to 4 h, the time left, cancel (#346) | `index.html` `#bannerSleepTimer`, `app/app_activities_state.js` `updateSleepTimerControl` | ❌ | 7.3 | ☑ #509 |

### 2.3 Platform (Capacitor)

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 2.3.01 | 📱 Native app detection (`Capacitor.isNativePlatform`): native-only cards and the Hubs page | `app/app_core.js`, `data-native-only` | 🟡 detected in the API client only; no native-only screens | 15 | ☐ |
| 2.3.02 | 📱 Haptic tap on remote buttons | `remote/engine_base.js` (`@capacitor/haptics`) | ✅ | 15 | ☐ |
| 2.3.03 | Settings kept in Capacitor Preferences on Android, `localStorage` in a browser | `storage.js` | ✅ `storage.js` | 15 | ☐ |
| 2.3.04 | Status bar colour from the `theme-color` meta (`@capacitor/status-bar` is a dependency, imported nowhere) | `index.html` | ✅ same meta | 15 | ☐ |
| 2.3.05 | 📱 App too old for the Hub (`/health` `min_app_version`): modal with Reload, Clear cache, Continue anyway | `showOutdatedAppModal` | ❌ | 15 | ☑ #631: in wrapped apps only, as the legacy check was native only; the app's release against `min_app_version`. Unlike the legacy modal, no Reload or Clear cache: a wrapped app loads its own bundle, so neither brings a newer one. The dialog says to install the newer release, with Continue anyway, which holds until the app is closed unless the Hub asks for a newer version |

## 3. Remote tab (running activity)

Legacy: `#view-activity-remote`, `renderActivityRemote`, the remote engine in `remote/`.
the retired v3 UI: `views/remote.js`, `remote/engine.js`, `remote/bt-input.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 3.01 | 📱 No Hub configured: card with "Scan Network" and "Manage Hubs" | `renderActivityRemote` | ❌ | 7.7 | ☐ card, Manage Hubs: #509 |
| 3.02 | Hub unreachable: card with "Retry Connection" | `renderActivityRemote` | ❌ | 10.3 | ☑ #509 |
| 3.03 | Nothing running: a "Standby" heading over a grid of activity tiles (icon, name on several lines), one tap starts it (#498) | `renderActivityRemote` | ✅ activity chips in the selector bar | 7.1 | ☑ #509 |
| 3.04 | Header: activity name and icon | `remote/engine_base.js` `render` | ✅ | 7.3 | ☑ #538 |
| 3.05 | Sub-tabs: Remote, Commands, Keypad, Keyboard, Mouse (the last two only with a Bluetooth device in the activity) | `engine_base.js` | ✅ Remote, Commands, Keypad, BT input | 7.3 | ☑ #538, #617 |
| 3.06 | Remote grid: 40 slots, default layout made from the activity's devices (navigation, volume, channel, transport, numbers) | `engine_base.js` `generateDefaultLayout`, `engine_views.js` `renderRemoteGrid` | ✅ | 7.3 | ☑ #538; the keypad's keys follow a key saved in the layout, then the activity's Buttons step (the paired remotes' maps, first remote in slot order), then the name guess: #754; shown as a block (volume, arrows, OK, and three places below them, Home, Back and Exit by default) and a grid of sections, four slots a row, made from the saved 40 slots or read from the app's own record (`web_activity_<id>`) |
| 3.07 | Edit mode (pencil): tap a slot to add or change a button | `toggleEditMode`, `openSlotEditorModal` | ✅ | 7.3, 7.4 buttons editor | ☑ "Edit web remote" (admins, next to More keys): a press on a key or an empty slot of the remote opens its panel, beside it from 1200 px, in a sheet below; sections can be added, named, moved and removed, the block of arrows and volume hidden with the three places below it, every change undone. It replaces the list of buttons of #642, #754 and #770 |
| 3.08 | Slot editor: device, command, label | `openSlotEditorModal` | ✅ | 7.4 | ☑ any device of the Hub (the activity's first), the command from the command picker, the label, and where a key's command comes from; Try it sends it once. A key of the app's keeps its name and icon for its own commands, and can take its default back |
| 3.09 | Slot editor: style (dark, cyan accent, green, orange, red) | `openSlotEditorModal` `editBtnVariant` | ❌ | 7.4 | ☑ stored: #642; drawn as a tint of the key; the block and the four colour keys keep theirs |
| 3.10 | Slot editor: hold-repeat (auto, on, off) | `openSlotEditorModal` `editBtnHoldRepeat` | ❌ | 7.4 | ☑ with what auto does for the command: #642 |
| 3.11 | Clear a slot | `openSlotEditorModal` | ✅ | 7.4 | ☑ Remove leaves an empty slot; Move earlier, Move later and the section move a key, as does dragging it to another slot, the three places below the arrows included (mouse, or a finger held for 300 ms); two keys swap |
| 3.12 | Save the layout to the Hub, restore the Hub's layout, reset to the default layout | `saveCurrentLayoutToHub`, `restoreLayoutFromHub`, `resetCurrentLayout` (`/api/ui-remote-layout`) | ❌ kept on the device only | 7.4 | ☑ Save writes the changed activities to their own records (`web_activity_<id>`), the legacy layouts sent back as read, then shows the remote; Back to the default for the whole remote; Cancel or leaving asks about unsaved changes; the editor stays on its activity whatever runs; a layout saved elsewhere meanwhile is shown at once without unsaved changes, else said with Reload, and Save asks before it replaces it |
| 3.13 | A saved layout is cleaned of buttons whose device or command no longer exists | `sanitizeGrid`, `loadLayout` | ❌ | 7.3 | ☑ not shown on the remote: #538; the editor keeps such a button, says that it sends nothing, and leaves its removal to the user; the web record of a deleted activity is dropped on a save |
| 3.14 | Hold to repeat: a held volume or channel key repeats; tap vs hold sent to the Hub | `attachHoldToRepeat`, `isRepeatableCommand` | ❌ tap only | 10.1 | ☑ #538 |
| 3.15 | Commands: every command of the activity's devices, grouped by device, with search | `renderAllCommandsView` | ✅ | 7.3 More keys | ☑ #538 |
| 3.16 | Keypad: 0 to 9, with a device picker when several devices have numbers | `renderKeypadView` | 🟡 0 to 9 plus Clear and Enter; no picker: the key goes to the first device that takes it; sends the bare digit, where the legacy keypad takes the device's command named `1`, `number1`, `num1` or `digit1` (the Hub has no alias for digits, so a key saved as `Number1` is not found) | 7.3 | ☑ #538 |
| 3.17 | Keyboard: virtual keyboard, navigation (D-pad, OK, Back, Home, Menu), media keys, quick shortcuts (previous, next track), text box, Release all | `engine_bt_input.js` `renderKeyboardView` | 🟡 letters, numbers, Esc, Tab, Caps, Shift, Space, Enter, Backspace, navigation, text, Release all; no media keys, no shortcuts | 7.3 | ☑ #617 |
| 3.18 | Hold to repeat on keyboard keys | `engine_bt_input.js` (`attachHoldToRepeat`) | ❌ | 7.3 | ☑ #617 |
| 3.19 | When the Bluetooth request fails, a key falls back to the first saved command of the device from a list of names (Back, Return, Exit for Back) | `engine_bt_input.js` `sendKey` | ❌ | 7.3 | ☑ #617 (also while the host is not connected; never after a timeout, when the key may have gone out) |
| 3.20 | Mouse: touchpad with tap to click, scroll zone, left, middle, right click, wheel, speed (saved) | `engine_bt_input.js` `renderMouseView` | 🟡 drag, left and right click only | 7.3 | ☑ #617 |
| 3.21 | Bluetooth target shown: "Target: <name>" of the activity's Bluetooth device (no picker in the remote) | `engine_bt_input.js` | ✅ | 7.3 | ☑ #617 |
| 3.22 | Power Off from the banner | `#btnBannerPowerOff`, `stopActivity` | ✅ | 7.3 | ☑ #509 |
| 3.23 | Edit mode: drag a button onto another to swap them, or onto an empty slot to move it; a press without movement still opens the slot editor (#339) | `remote/engine_views.js` | ❌ | 7.4 | ☑ Move up or down in the list of buttons, no drag: #642 |

## 4. Devices tab (device remotes)

Legacy: `#view-control`, `renderControlView`. the retired v3 UI: `views/devices.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 4.01 | Device picker; the same remote engine with scope `device` | `renderControlView` | ✅ list, then the device | 7.5 | ☑ list and device page: #508; the device-scoped remote: #639 |
| 4.02 | Devices with "Hide in Devices tab" left out; message when all are hidden or none exist | `renderControlView` | ✅ | 7.5 | ☑ #508; a "Hidden devices (N)" row opens them (new): #1051 |
| 4.03 | Remote, Commands, Keypad, Keyboard, Mouse for the device | `remote/engine_*.js` | 🟡 Remote, Commands, BT input; no Keypad, no search in Commands | 7.5 | ☑ Commands with search: #508; Remote, its number pad (the legacy Keypad, in More keys as on the activity remote), Keyboard and Touchpad: #639, with the components of #617 |

## 5. Dashboard

Legacy: `#view-overview` (the Settings tab), `loadDashboard`. the retired v3 UI: part of `views/setup/system.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 5.01 | Firmware version | `#dashFirmwareVal` | ✅ System | 7.6 Hub | ☑ #507 |
| 5.02 | Uptime | `#dashUptimeVal` | ✅ System | 7.6 System | ☑ #507 |
| 5.03 | MQTT state and broker | `#dashMqttBadge`, `#dashMqttBrokerPreview` | ✅ MQTT page | 7.6 Integrations | ☑ #507 |
| 5.04 | Number of devices and commands | `#dashInventoryVal`, `#dashCommandsVal` | 🟡 devices count only | 7.6 System | ☑ #507 |
| 5.05 | Running activity, name and id | `#dashActiveActName` | ✅ Remote tab | 7.3 | ☑ #507 |
| 5.06 | Flash storage: free, used, data cache; refresh | `#dashFlashVal`, `refreshDiskSpace` | 🟡 free space only | 7.6 System | ☑ #507 |
| 5.07 | Software update state | `#dashUpdateBadge` | 🟡 check only | 7.6 Updates | ☑ #507; the Settings row Updates counts what waits: the Hub, the remotes, and the plugins once their catalog was read (#922) |
| 5.08 | Shortcut cards to every setup page, with live badges (RF state, BLE remote, BT host, keyboard, MQTT, IP, plugins count, disk, active Hub) | `index.html` `#view-overview` | 🟡 setup menu without badges | 7.6 Settings list | ☑ all but the BLE remote and keyboard badges: #507; the Bluetooth remote on the Remotes row (connected or paired, from `bt_status`) and the keyboard ready on the Bluetooth row once a host is connected: #651 |

## 6. Activities setup

Legacy: `#view-activities`, `app/app_activities_view.js`, `app/app_activities_editor.js`,
`app/app_activities_sim.js`. the retired v3 UI: `views/setup/activities.js`, `components/sequence-editor.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 6.01 | Current Hub state card: running activity, status badge | `#actCurrentBanner` | ❌ | 7.4 | ☑ #510 |
| 6.02 | List of activities, Refresh, "+ New Activity" | `loadActivitiesView` | 🟡 no Refresh button (the list loads when the page opens) | 7.4 | ☑ #510 |
| 6.03 | Activity cards: icon, name, status (running, standby), number of turn-on and turn-off steps, participating devices | `loadActivitiesView` | 🟡 icon, name, device count | 7.4 | ☑ #510 |
| 6.04 | Run or Turn off button on each card | `loadActivitiesView` | ❌ start from the Remote tab only | 7.4 | ☑ #510 |
| 6.05 | Power Off entry in the list (its Turn off button fails: section 22) | `loadActivitiesView` | ❌ | 7.4 | ☑ #510 |
| 6.06 | Change the icon from the card, saved at once | `loadActivitiesView` (`.btn-act-icon`) | ❌ in the editor only | 7.4 | ☑ in the editor's first step, saved with it: the rows of the list have no action for it |
| 6.07 | Editor in three tabs (profile, turn-on, turn-off) | `#actEditTabsNav` | 🟡 one page | 7.4 editor | ☑ #510: a wizard (name and icon, devices and roles, inputs, review), the sequences in a Steps step of their own before Review: #873; its Buttons step, the control roles on every paired Harmony remote (the RF remotes; the Homatics B25 keeps its own map): #625; a wide row's Buttons and the editor's menu open a paired remote's map on the activity (7.4): #641 |
| 6.08 | Editor tab 1: name, display order (0 to 99), icon (list of 28 and full picker) | `openActivityEditor` | 🟡 no display order | 7.4 editor | ☑ name, order, the 28 icons: #510; the full icon picker ("More icons"): #641 |
| 6.09 | Editor tab 1: participating devices with power order (earlier, later, remove) | `openActivityEditor` | 🟡 devices without order | 7.4 | ☑ #510 |
| 6.10 | Editor tab 2 and 3: turn-on and turn-off sequences | `renderSequenceList` | ✅ | 7.4 | ☑ #510; Power Off's two sequences, when everything turns off and when leaving Power Off: #743; the Steps step of the editor, which says when a step replaces a device's own power steps: #873; an `If` step (roadmap 3.15) with its condition and the steps of its two branches, on a Hub with `step_conditions` |
| 6.11 | Step types: command (tap or hold, hold seconds), delay (ms), Switched (marks the activity started early, the rest runs in the background) | `addSequenceStep` | 🟡 no Switched step | 7.4 | ☑ #510 |
| 6.12 | Move a step up or down, delete a step | `addSequenceStep` | ✅ | 7.4 | ☑ #510 |
| 6.13 | Test Live for the turn-on and the turn-off sequence (runs the steps on the Hub) | `testLiveSequence` (`/api/activity-test-sequence`) | 🟡 turn-on sequence only | 7.4 | ☑ #616; off for a sequence with an `If` step |
| 6.14 | Reads sequences stored as text lines (`Delay\|...`, `Switched`, `IRCommand\|<device>\|<command>`) | `openActivityEditor` | ❌ typed steps only | 7.4 | ☑ #510 |
| 6.15 | Save, Cancel, Delete with confirmation | `saveCurrentActivity`, `deleteCurrentActivity` | ✅ | 7.4 | ☑ #510; Save on every step of an existing activity: #1017 |
| 6.16 | Transition simulator: pick from and to, shows the phases (exit, power off, power on, warm-up, enter, switch point), deferred tail, timeline and step count | `simulateActivityTransition` | ❌ | 7.4 | ☑ #723 (the rules of the Hub's own plan, `orch_build_steps()`, less Home Assistant power by class, the Bluetooth link close and a device-power job just taken over; phase 3, roadmap 3.2 and 3.10, may change them); an `If` step is one line without a time |
| 6.17 | Hidden for the `user` role: New, Edit, icon buttons | `applyRoleRestrictions` | ❌ | 7.6 Users and access | ☑ #510 |

## 7. Devices setup (Device Studio)

Legacy: `#view-ir`, `app/app_devices_studio.js`, `app/app_devices_irdb.js`,
`app/app_harmony_search.js`, `app/app_icons_picker.js`, `device_templates.js`, `irdb.js`.
the retired v3 UI: `views/setup/devices-studio.js`, `views/setup/harmony-search.js`,
`views/setup/plugin-fields.js`, `views/setup/plugin-pairing.js`, `utils/irdb.js`.

### 7.1 Creating a device

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 7.1.01 | New device: name, type (IR, BT, MQTT, HTTP, TCP, Combined, plugin types), manufacturer, model, icon (23 types and full picker) | `#studioNewDeviceBox`, `submitNewDeviceProfile` | 🟡 IR and plugin types only, no icon | 7.5 add device | ☑ #537 (name, type, manufacturer, model, the 23 icons), #618 (the full picker) |
| 7.1.02 | Combined device: tick the transports (IR, BT, HTTP, TCP, MQTT, plugin) and pick the plugins, one or more since #395, each with its settings | `#newDeviceTransportsWrap`, `submitNewCombinedDevice` | ❌ | 7.5 | ☑ #537 |
| 7.1.03 | Plugin type not installed: offer to install it first | `ensurePluginInstalled` | ❌ | 7.5 | ☑ #537 |
| 7.1.04 | Plugin device that needs pairing (TV PIN, listen mode) | `handleDeviceTypeChanged`, `openPluginPairingModal`, `runListenPairing` | ✅ `plugin-pairing.js` | 7.5 | ☑ #537 |
| 7.1.05 | From template (Denon, Kodi, Sonos, ...): search, pick, fill the fields, transports; installs the plugin it needs | `#tplModal`, `openTemplatePicker`, `createDeviceFromTemplate` | ❌ | 7.5 | ☑ #537 |
| 7.1.06 | A new plugin device, also a Combined one or one from a template, gets the command sequences among the plugin's default commands (`transport: "macro"`), with their steps and `stopOnError` (#609) | `plugin_fields.js` `pluginDefaultCommand`, `pluginCombinedCommand`, `device_templates.js` | 🟡 plugin devices only | 7.5 | ☑ #609 |
| 7.1.07 | Combine devices: tick 2 to 8 devices in order (the first one's settings lead), name the new Combined device, download a full backup first, preview what moves (renamed commands, activities, devices, remote maps and layouts), then combine: the Hub moves every reference and deletes the old devices, all or nothing (`docs/API.md` 3.11) | not in the legacy UI | ❌ | 7.5 | ☑ |
| 7.1.08 | Commands right after the creation, for a device that starts without any: learn from the remote, search the databases, paste a code, or the form of its transport; "Later" opens its Commands tab | `submitNewDeviceProfile`, `renderIrView` (opens the device beside its add panel) | ❌ | 7.5, 10.2 | ☑ |

### 7.2 Device page

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 7.2.01 | Device selector, properties line (type, brand, model) | `#manageDeviceSelect`, `updateStudioDeviceView` | ✅ list then device | 7.5 device page | ☑ #644 |
| 7.2.02 | Mobile segmented nav: Commands, Add / Learn, Device Settings | `#irStudioMobileNav` | 🟡 one page of cards | 7.5 | ☑ #644: one column at every width; Commands tab, Add command (#621) and the Settings gear (#539; from 840 px a "Device settings" button under the tabs) are the three places |
| 7.2.03 | Edit details: name, manufacturer, model (the type is shown but not saved: only "Convert to combined" changes it) | `#devEditConfigBox`, `saveDeviceDetails` | ❌ only icon, visibility and plugin settings can be changed | 7.5 device settings | ☑ #539 |
| 7.2.04 | Change transports of a combined device, and its plugins (one or more, #395); convert a device to combined | `saveDeviceTransports`, `#btnDevConvertCombined` | ❌ | 7.5 | ☑ #539 |
| 7.2.05 | Icon | `#editDevIcon` | ✅ | 7.5 | ☑ #539 |
| 7.2.06 | IR timings: inter-device delay, inter-key delay, hold inter-key delay, press min repeats | `#devEditTimingsBox` | ❌ | 7.5 | ☑ #539 |
| 7.2.07 | Power: power-on delay, keep powered on | `#devEditPowerBox` (`/ir/device-power`) | ❌ | 7.5 | ☑ #539 |
| 7.2.08 | Power sequences modal: power-on and power-off steps (command, delay) | `#powerSeqModal`, `saveDevicePowerSequences` | ❌ | 7.5 | ☑ #539 |
| 7.2.09 | Visibility: hide on remote, hide in Devices tab | `#devHideOnRemote`, `#devHideInDevicesTab` | ✅ | 7.5 | ☑ #539 |
| 7.2.10 | BT auto-reconnect: on or off, duration, delay, trigger command | `#devEditBtReconnectBox` | ❌ | 7.5 | ☑ #539 |
| 7.2.11 | BT delay auto-detect: sends the power command, times the connection, suggests and applies the delay | `#btDelayCalibrateModal`, `startBtDelayCalibration` | ❌ | 7.5 | ☑ #539, the measure completes since #704 |
| 7.2.12 | IR blaster assignment: none, all, Hub internal, blaster 1, blaster 2, and the three pairs | `#curDevPortSelect` | 🟡 four choices, when the device is created only | 7.5 | ☑ #539 |
| 7.2.13 | BT host of the device: state, connect, disconnect, unpair, pair (keyboard or PS3 profile), link a known host, pairing help | `#curDevBtBox` | ❌ | 7.5 | ☑ #539 |
| 7.2.14 | Plugin settings of a plugin device | `plugin_fields.js` | ✅ `plugin-fields.js` | 7.5 | ☑ #539 |
| 7.2.15 | Delete device; "device in use" dialog lists the activities, keys, slots and B25 keys that use it | `#btnDeleteCurrentDevice`, `decision_dialogs.js` | ✅ `components/hub-decisions.js` | 7.5 | ☑ #539 |
| 7.2.16 | Link to the BT HID code reference | `index.html` | ❌ | 7.5 | ☑ #539 |
| 7.2.17 | Inputs: a name and the command that selects it, up to 32, add, remove, checked before the save; a Home Assistant device's list is shown, not edited (#549) | `app/device_inputs.js`, `app/app_devices_studio.js` | ❌ | 7.5 | ☑ #648 |
| 7.2.18 | Inputs: a command that is a sequence (a macro, `"transport": "macro"`) is marked as one in the command list ("Input FM (sequence)"), and a hint says that an input reached by several commands names a sequence made with "+ Sequence / Macro" | `app/device_inputs.js` (`macroCommandNames`), `app/app_devices_studio.js` (`#devInputsMacroHint`) | ❌ | 7.5 | ☐ |
| 7.2.19 | Bluetooth host identity: the name and SDP Device ID (vendor and product id) the Hub advertises to this host, stored as `btName`, `btVendorId`, `btProductId`; empty leaves the Hub default, checked like the Hub (1 to 63 printable characters, ids 0x0000 to 0xFFFF); the pairing form offers the device's name as its default | none (new, #893) | ❌ | 7.5 | ☑ |

### 7.3 Commands of a device

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 7.3.01 | List with count and filter | `#curDevCmdsWrap`, `renderStudioCommandsList` | 🟡 no filter | 7.5 | ☑ #545; past 255 commands, a notice here and where a command is added says what a remote's page of the device leaves out |
| 7.3.02 | Send, edit, delete a command; locked commands marked | `renderStudioCommandsList` | 🟡 send and delete only | 7.5 | ☑ #545, #965 (duplicates one as a new command) |
| 7.3.03 | Edit modal: name, protocol (raw, keycode), payload, repeats (1 to 10; the app takes 1 to 20, as the Hub stores them), emitter port, test | `#cmdEditModal`, `openCommandEditModal` | ❌ | 7.5 | ☑ #545 |
| 7.3.04 | Combined device: pick the transport the add and edit panels work on | `#combinedTransportRow` | ❌ | 7.5 | ☑ #615 |
| 7.3.05 | "IR" badge on a plugin command with an infrared alternative, lit while the alternative is on | `plugin_fields.js` `irAltBadgeHtml` | ✅ `plugin-fields.js` `irAltBadge` | 7.5 | ☑ #615 |
| 7.3.06 | Hold behaviour of a command: auto, fire once, repeat while held; a badge in the list (#497) | `app/app_devices_studio.js` | ❌ | 7.5 | ☑ #545 |

### 7.4 Adding commands

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 7.4.01 | Learn: capture from a remote (auto, keycode, NEC, raw), shows NEC hex, Harmony code, raw timings; test; save | `#addModeLearn`, `captureIrSignal` | 🟡 capture, test, save without the format choice | 7.5 tools | ☑ #628, #695 (the app reads NEC from the raw timings; the Hub gives those only) |
| 7.4.02 | Harmony archive: manufacturer then model (datalists), specs card, power commands, target device, select all or none, filter, test blast, import selected | `#harmonySearchPanel`, `setupHarmonyArchiveSearch` | 🟡 manufacturer, model, target device, import of the whole codeset; no specs card, power commands, selection, filter or test | 7.5 | ☑ #628 |
| 7.4.03 | Community databases: Flipper-IRDB, probonopd/irdb, LIRC, SmartIR; search index, load file, preview, import | `#legacyDbSearchPanel`, `app_devices_irdb.js` | ❌ (`utils/irdb.js` is there, no screen) | 7.5 | ☑ #643; the SmartIR air-conditioner picker is 7.4.12 (#659); the preview shows every command of the file and why one is skipped |
| 7.4.04 | Pronto hex or raw paste: blast, save | `#addModePaste` | ✅ | 7.5 | ☑ #643; the app also takes a pasted list, one command per line, with a preview |
| 7.4.05 | BT standard keys: filtered catalog of HID keys, test on host, add | `#addModeBtPresets`, `renderBtPresetsList` | ❌ | 7.5 | ☑ #621 |
| 7.4.06 | BT custom HID code or script (`HID:<page>:<usage>`, `BT:SCRIPT:`), quick suggestions, test, save | `#addModeBtCustom` | ❌ | 7.5 | ☑ #621, #703 (the test of a script) |
| 7.4.07 | MQTT command: name, common actions, topic (with the base topic of the Hub) and payload preview, test publish, save | `#addModeMqtt`, `updateMqttTopicPreview`, `app/mqtt_topic.js` | ❌ | 7.5 | ☑ #621 |
| 7.4.08 | HTTP or TCP connection: host, port, timeout, wait before closing (plain TCP; the web app only, #1030), TLS (verify, pin, insecure), headers, auth (none, basic, bearer); save, test, forget pinned key | `#addModeNet`, `saveNetConnection`, `forgetNetPin` | ❌ | 7.5 | ☑ #624 |
| 7.4.09 | HTTP or TCP command: method, path, body, content type, headers; TCP payload as text or hex; placeholders; test, save | `#addModeNet`, `saveNetCommand` | ❌ | 7.5 | ☑ #624 |
| 7.4.10 | Plugin commands: catalog with filter (the default commands and, since #422, the optional ones), add one, add the defaults; a plugin's command sequence is added with its steps (#609) | `#addModePluginPresets`, `renderPluginPresetsList` | ❌ | 7.5 | ☑ #626, #609 (a plugin's command sequences) |
| 7.4.11 | Plugin custom command (`PLUGIN:<id>:<cmd>`), test, save | `#addModePluginCustom` | ❌ | 7.5 | ☑ #626 |
| 7.4.12 | SmartIR air conditioner file: pick the modes, fan speeds, swing and temperature range, the codes that match are ticked for the import (#347) | `app/app_devices_irdb.js`, `irdb.js` `climateOptions` | ❌ (`utils/irdb.js` reads the file, no screen) | 7.5 | ☑ #659 |
| 7.4.13 | Command sequence (macro) of a device: command steps of any of its transports, waits, holds, up to 32 steps, saved as one command (#497); a step's `stopOnError` is kept, not shown (#609) | `app/app_devices_studio.js` | ❌ | 7.5 | ☑ #508, #609 (`stopOnError` kept) |

## 8. Bluetooth settings and hosts

Legacy: `#view-bluetooth`, `app/app_bluetooth.js`, `app/bt_pin_dialog.js`, `app/bt_forget.js`.
the retired v3 UI: `views/setup/bt-hosts.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 8.01 | BTstack service state, PID, backend; Refresh | `loadBtView` | 🟡 stack state and Refresh; no PID or backend | 7.6 Bluetooth | ☑ #513 |
| 8.02 | Connected host name and address, HID link state, physical BLE remote state | `#btStatus*` | 🟡 active link; no BLE remote state | 7.6 Bluetooth | ☑ #513 |
| 8.03 | Pairing mode: Hub name it shows, target device, profile (keyboard, PS3); start, stop; disconnect all | `toggleBtPairing` | 🟡 no Hub name field, no disconnect all | 7.6 Bluetooth | ☑ #513 |
| 8.04 | PIN entry when the host asks for one | `#btPinBox`, `bt_pin_dialog.js` | ✅ | 7.6 Bluetooth | ☑ #513 |
| 8.05 | Paired hosts: connect, disconnect, forget, assign to a device | `#btDevicesList` | 🟡 no assign | 7.6 Bluetooth | ☑ #513 |
| 8.06 | Diagnostics log with Clear | `#btLog`, `appendBtLog` | ❌ | ? 7.6 Bluetooth | ☑ #513 |
| 8.07 | Live refresh from `bt_status` events | `onLiveState` | ✅ | 9 | ☑ #513 |
| 8.08 | HID pages a keyboard host gets (keyboard, media keys, mouse): chosen when pairing, on this page and on the device page; changed for a known host, sent at once when it is connected; a page it did not pair with asks for a new pairing (#349) | `app/bt_pages_ui.js`, `app/app_bluetooth.js`, `#curDevBtPairPages` | ❌ | 7.6 Bluetooth, 7.5 | ☑ this page's pairing and hosts: #513; the device page's pairing: #539 (it uses the same pairing form) |

## 9. Bluetooth keyboard and macros

Legacy: `#view-bt-keyboard`, `app/app_bluetooth.js`. the retired v3 UI: `views/setup/bt-keyboard.js` (links to the Remote tab's BT input).

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 9.01 | Target host picker (automatic or a paired host), Release all | `#btTargetHostSelect`, `#btReleaseAll` | 🟡 Release all in the Remote tab; no picker | 7.3 | ☑ #617, #622: automatic is the host the Hub's keys go to, picked first while connected, until another host is chosen |
| 9.02 | Full keyboard: Esc, F1 to F12, Ins, Del, numbers, QWERTY, Caps, Shift, Ctrl and other modifiers, Space, Home, End, Page Up, Page Down, Backspace, Enter | `#btKeyboardContainer` | 🟡 no F1 to F12, Ins, Del, Home, End, Page Up, Page Down or modifiers | 7.3 keyboard mode | ☑ #617, #696 (`keyboardhome`; `home` stays Android's Home, in the navigation block) |
| 9.03 | D-pad and OK, Back, Home, Menu | `index.html` | ✅ | 7.3 | ☑ #617 |
| 9.04 | Media: volume up and down, mute, play-pause, rewind, forward | `index.html` | ❌ | 7.3 | ☑ #617 |
| 9.05 | Touchpad with speed (3 to 20), ripple, scroll zone, left, middle, right click, wheel, coordinates | `#btMouseContainer`, `setupBtTouchpad` | 🟡 drag, left and right click only | 7.3 | ☑ #617 |
| 9.06 | Type text: send, clear | `sendBtDirectText` | 🟡 Send (empties the box), no Clear button | 7.3 | ☑ #617 |
| 9.07 | Macro script studio: `TEXT`, `KEY`, `WAIT`, delay between keys, run, stop | `runBtMacroScript` | ❌ | ? 7.5 tools | ☑ #622 |
| 9.08 | Save a macro as a device command | `saveBtMacroCommand` (`/bt/command`) | ❌ | ? 7.5 tools | ☑ #622 (since #680 the Hub runs the saved macro too, from any button or activity) |
| 9.09 | Saved BT devices and macros, delete a macro | `renderBtSavedCommands` (`/bt/delete-command`) | ❌ | ? 7.5 tools | ☑ #622 |

## 10. Bluetooth remote (Homatics B25)

Legacy: `#view-remotes`, `app/app_remotes_b25.js`. the retired v3 UI: `views/setup/b25-remote.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 10.01 | Status: paired name, address, state, badge | `updateB25StatusUI` | ❌ | 7.6 Remotes | ☑ #513 |
| 10.02 | Scan BLE remotes, stop scan, pick one, pair, scan log; unpair the paired one after a confirmation | `scanB25Remote`, `pairB25Remote`, `unpairB25Remote` | 🟡 scan only, no pair, no stop, no unpair | 7.6 Remotes | ☑ #513, #686 |
| 10.03 | Activity context picker | `#b25ActivitySelect` | ✅ | 7.6 Remotes | ☑ #513 |
| 10.04 | Picture of the remote with 38 hotspots (power, input, numbers, colours, assistant keys, D-pad, volume, channel, app keys) | `index.html` `#b25ColVisual` | 🟡 list of keys | 7.6 Remotes | ☑ #513 |
| 10.05 | Mapping modal: unmapped, device command, start activity, stop activity; clear, apply | `#b25BtnModal`, `applyB25Mapping` | ❌ read only | 7.6 Remotes | ☑ #513 |
| 10.06 | Save all mappings | `saveAllB25Mappings` (`/api/remote-mapping-save`) | ❌ | 7.6 Remotes | ☑ #513 |
| 10.07 | Auto-map from a BT device | `autoMapB25Preset` | ❌ | 7.6 Remotes | ☑ #513 |
| 10.08 | Clear Map: empties the editor's map after a confirmation, written by Save all (#342) | `clearAllB25Mappings` | ❌ | 7.6 Remotes | ☑ #513 |

## 11. Harmony RF remote

Legacy: `#view-rf-remote`, `app/app_remotes_rf.js`, `app/app_remotes_screen.js`.
the retired v3 UI: `views/setup/remote.js`, `views/setup/remote-buttons.js`.

### 11.1 Receiver, slots, pairing, firmware

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 11.1.01 | RF service off: warning with "Enable RF service" | `#rfDisabledBanner` | ❌ | 7.6 Remotes | ☑ #506 |
| 11.1.02 | Receiver: firmware, Hub RF address, pairing state | `refreshRfStatus` | 🟡 pairing state only | 7.6 Remotes | ☑ #506 |
| 11.1.03 | One card per slot (six slots): product, firmware, config version, RF address, battery (percent, millivolts, charging), in sync or not | `renderRfSlotCard`, `syncRfSlotCards` | 🟡 no versions, battery, sync state | 7.6 Remotes | ☑ #506 |
| 11.1.04 | Per slot: pair, unpair, remote settings, pull config, refresh | `#rfSlotCardTpl` | 🟡 pair and unpair only | 7.6 Remotes | ☑ #506 |
| 11.1.05 | Cancel pairing, unpair all, refresh all | `#rfStopPairBtn`, `#rfUnpairBtn`, `#rfRefreshBtn` | 🟡 no unpair all | 7.6 Remotes | ☑ #506 |
| 11.1.06 | Firmware update over RF per slot, with progress, abort, locks during OTA | `startRemoteOta` | 🟡 one button, no per-slot progress; a slot that needs one USB update (`needs_usb`) or the move to Linux 6.18 (`needs_kernel6`) says so instead | 7.6 Updates | ☑ #506; since #922 it starts on Settings, Updates, after the Hub's, alone or with Update all; the slot card links there and shows how it ended (up to date in the version the remote reports, stopped, failed) |
| 11.1.07 | Pull config from a remote | `pullConfigFromRemote` (`/api/rf/pull-config`) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.1.08 | Push config to the remote | `pushConfigToRemote` | ✅ | 7.6 Remotes | ☑ #506 |

### 11.2 Remote settings (per slot)

`#rfConfigModal`, `openRfConfigModal`, `saveRfConfig` (`/api/rf/remote-config`). In the new app they
are on the page of the button map (11.3), saved with it, since #1083.

| ID | Function | the retired v3 UI | Target | New app |
|---|---|---|---|---|
| 11.2.01 | Remote language (Hebrew since #459) | ❌ | 7.6 Remotes | ☑ #506, Hebrew: #459 |
| 11.2.02 | Confirm activity switch | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.03 | Headless mode (no screen), with two confirmations | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.04 | Display brightness (1 to 5) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.05 | Screen timeout (10 to 120 s) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.06 | Button backlight (always off, on when awake, night schedule only) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.07 | Night start and end hours | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.08 | Home layout (theme, list, grid, carousel) | ✅ | 7.6 Remotes | ☑ #506 |
| 11.2.09 | Touchscreen on or off, capacitive buttons, touch sensitivity (1 to 3) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.10 | Physical button navigation | ✅ | 7.6 Remotes | ☑ #506 |
| 11.2.11 | Motion (gyro) wake | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.12 | Power debug log | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.13 | On-screen number pad on or off (#421) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.14 | Font size: normal, large, extra-large (#421) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.15 | Key delivery acknowledgement and retry (#497) | ❌ | 7.6 Remotes | ☑ #506 |
| 11.2.16 | Icons of the Home Assistant row and of each kind of its devices, for every remote (`/api/ha-bridge/icons`) | ❌ | 7.6 Remotes | ☑ new app only |

### 11.3 Button map

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 11.3.01 | No remote paired: message | `#rfNoRemotesPairedMsg` | ❌ | 7.6 Remotes | ☑ #540 |
| 11.3.02 | Slot switcher | `#rfRemoteSlotSelectorBar`, `switchRemoteSlot` | ✅ | 7.6 Remotes | ☑ #540; since #1083 a tab per paired remote, the Bluetooth remote included, which keeps the activity, and "Edit remotes" on the Remote tab opens the page; an unpaired slot's map opens by its address |
| 11.3.03 | Scope: activity or device; activity picker (with Off / idle defaults); device picker | `#remoteActivitySelectCard` | ✅ | 7.4 button maps | ☑ #540 |
| 11.3.04 | Copy another slot's mappings, its remote settings or both (#421). Both UIs warn on empty maps, check the source before copying buttons and make settings opt-in; a remote without a screen leaves out what it cannot show | `copySlotMappings`, `#rfCopySlotModal`, `#rfEmptyMapNotice`, `confirmCopySlotModal` | ✅ | 7.6 Remotes | ☑ #540, notice #590, ☑ source check |
| 11.3.05 | Save all to the Hub; push to the remote | `saveAllRemoteMappings`, `pushRemoteConfiguration` | ✅ | 7.4 | ☑ #540 |
| 11.3.06 | Touch remote picture with hotspots: Off, transport, Exit, Menu, volume, D-pad, channel, Mute, Back, DVR, Guide, Info, colours, home-automation keys (`Ha1`, `Ha3` the lights on the left, `Ha2`, `Ha4` the plugs on the right, as an Elite sends them; a Companion has `Ha2` and `Ha3` the other way round, #825) | `#remoteShell` | ✅ drawn by the remote renderer | 7.4 | ☑ #540, home keys #826 |
| 11.3.07 | Screen preview drawn by the remote's own code (wasm) | `updateRemoteScreenCanvas` | ✅ `remote/remote-renderer.js` | 7.4 | ☑ #540 |
| 11.3.08 | Companion, Smart Control and Smart Keyboard pictures (activity keys, playback, numbers, the Companion's home keys in the touch remote's order; the Smart Keyboard's typing keys) | `#companionRemoteShell`, `#smartKeyboardShell` | ✅ | 7.4 | ☑ #540, home keys #826 |
| 11.3.09 | Number pad page of touch remotes | `#remoteNumpadPanel` | ✅ | 7.4 | ☑ #540 |
| 11.3.10 | Screen view bar: Activities, Buttons, Devices | `#remoteScreenViewBar` | ✅ | 7.4 | ☑ #540 |
| 11.3.11 | Capacitive keys reserved for physical navigation | `selectRemoteButton` | ✅ | 7.4 | ☑ #540 |
| 11.3.12 | Mapping modal actions: none, command, start activity, stop activity, help; a key with no binding of its own shows the one the Hub falls back to (Off / idle, `default`, the only activity), and none overrides it (#391) | `#remoteBtnModal` | ✅ | 7.4 | ☑ #540 |
| 11.3.13 | ~~Mapping modal actions: sequence, script (`KEY ...`)~~ Dropped: the Hub runs neither from a remote key (`rf_keymap.c` has no script or sequence action). Sequence: removed in #473. Custom Script: offered by the legacy page, never run by the Hub. The new app shows a stored one, read-only with a note, keeps it on save and lets the key be cleared or rebound | `#remoteSequenceFields`, `#remoteScriptFields` | ❌ | 7.4 | ☑ #540 |
| 11.3.14 | On-screen touch buttons per activity or device: add, label, icon, move, remove | `renderRemoteScreenButtons`, `addRemoteScreenButton` | ❌ | 7.4 | ☑ add, label, move, remove on the slot page: #619; the icon, from the full icon picker, with icon only once it has one: #641; on device pages, and a command's own icon as the default: #954 |
| 11.3.15 | Preset: map navigation, volume, playback and colour keys from a device | `autoMapRemotePreset` | ❌ | 7.4 | ☑ #540 |
| 11.3.16 | Preset: map the number keys from a device | `autoMapRemoteNumbers` | ✅ | 7.4 | ☑ #540 |
| 11.3.17 | Gesture keys of touch remotes, per activity: swipe up, down, left, right and tap (`SwipeUp` .. `Tap`), each box named; hidden in Off / idle; a note to update the remote when the slot reports no gesture screen (`gestures` of `/api/rf/status`) | `#remoteGesturePanel`, `slotGestureScreen` | ❌ | 7.4 | ☑ slot page: #540 (per activity, hidden in Off / idle, the note and no boxes when the slot's remote reports no gesture screen); tested: #647 |
| 11.3.18 | Clear Map: empties the slot's map in the editor after a confirmation, written by Save all (#342) | `clearAllRemoteMappings` | ✅ | 7.4 | ☑ "Clear the map", confirmed, empties the editor's copy; Save writes it, Revert brings the Hub's back: #658 |
| 11.3.19 | Sleep timer action on a key or a screen button: open the remote's sleep timer screen, start it for 15 min to 4 h, or cancel it (#346) | `app/app_remotes_screen.js` `sleepTimerOptions` | ❌ | 7.4 | ☑ keys: #506; screen buttons: #619 |
| 11.3.20 | Number pad per activity: on or off, the device its keys control (#421); the page the activity opens on: its commands, its number pad or its favourites (`startPage`, #832) | `#remoteActNumpadEnabled`, `#remoteActNumpadDevice`, `#remoteActStartPage` | ❌ | 7.4 | ☑ #540; the page it opens on: #905 |
| 11.3.21 | Favorites grid per activity (3×4, scrolls past 12): on or off, icon only, add, label, icon, command, confirm (#421) | `#remoteSectionFavorites` | ❌ | 7.4 | ☑ the binding of a saved favorite: #540; the grid on or off, icons only, add, label, icon, command, confirm, move and remove, at most 48, on a running activity of a touch remote: #661; import from a channel list (pasted, CSV, text or M3U), each channel a "Channel <number>" sequence of the channel device: #1101 |
| 11.3.22 | Screen buttons: width (full, half, third), icon only, confirm with a second press (#421) | `renderRemoteScreenButtons` | ❌ | 7.4 | ☑ #619; icon only and confirm on device pages: #954 |
| 11.3.23 | Long press and double press of a key, each with its own binding; long press time and double press window (#497) | `app/app_remotes_screen.js` | ❌ | 7.4 | ☑ #506, #540 |
| 11.3.24 | Key layers: create, rename, delete, map a layer's keys; the Toggle Key Layer action, with its target layer and a feedback command for on and off (#497) | `app/app_remotes_screen.js` | ❌ | 7.4 | ☑ all but rename: #540; rename, in a sheet that refuses a bad or a taken name, the keys that toggle the layer following it (an activity's own layer keeps its name): #658 |

## 12. MQTT and Home Assistant

Legacy: `#view-mqtt`, `app/app_settings_system.js`. the retired v3 UI: `views/setup/mqtt.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 12.01 | Broker: enabled, host, port, user, password (blank keeps it), base topic, client id, discovery prefix, HA discovery; status badge | `#mqttForm`, `saveMqttSettings` | 🟡 no enabled switch, no client id | 7.6 Integrations | ☑ #515 |
| 12.02 | Supported topics reference (send command, channel, sync, activity, config, state) | `#mqttTopicsGuide` | ❌ | ? 7.6 Integrations | ☑ #515 |
| 12.03 | `scripts.yaml` example for `harmony_send_command` | `index.html` | ✅ | ? 7.6 Integrations | ☑ #515 |
| 12.04 | Action builder: device, commands queue (move, remove, clear), delay, hold, repeats, indent, device id; YAML preview, copy, test on the Hub | `#haActionBuilderCard` | ✅ | ? 7.6 Integrations | ☑ #515 |
| 12.05 | Live status from `mqtt_status` events | `onLiveState` | ✅ | 9 | ☑ #515 |
| 12.06 | Home Assistant bridge card: state, instance name and ID (copy), connected since or left at, devices and those no longer exported, live from `ha_bridge`, and Forget instance (admin only, asks first, reports removed and kept) | — (new app only; legacy work dropped on #633) | ❌ | 7.6 Integrations | ☑ #877 |

## 13. Network

Legacy: `#view-network`, `app/app_settings_system.js`. the retired v3 UI: `views/setup/network.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 13.01 | Status: connection, interface, IP, mask, gateway, MAC, USB mode, Ethernet adapter, Wi-Fi | `renderNetworkStatus` | 🟡 IP, type, interface, MAC | 7.6 Network | ☑ #515 |
| 13.02 | `ifconfig` output and routes | `#netIfconfigPre`, `#sysNetInfoPre` | ❌ | ? 7.6 Network | ☑ #515 |
| 13.03 | Ethernet: DHCP or static (IP, mask, gateway, DNS) | `#ethernetForm` | ❌ DHCP only | 7.6 Network | ☑ #515 |
| 13.04 | USB Wi-Fi setup and USB Wi-Fi adapter switches, adapter state | `#usbWifiSetupToggle`, `#usbWifiAdapterToggle` | ✅ | 7.6 Network | ☑ #515 |
| 13.05 | Save, Save and apply, Save and reboot (Ethernet and Wi-Fi) | `saveEthernetConfig`, `saveWifiConfig` | 🟡 one action | 7.6 Network | ☑ #515 |
| 13.06 | Wi-Fi scan with signal strength | `scanWifiNetworks` | ✅ | 7.6 Network | ☑ #515 |
| 13.07 | Wi-Fi: SSID, password (keep current), hidden, open network | `#wifiForm` | 🟡 no hidden, open, keep | 7.6 Network | ☑ #515 |
| 13.08 | Test a Wi-Fi network before switching | `testWifiConfig` (`/api/wifi-test`) | ❌ | 7.6 Network | ☑ #515 |
| 13.09 | Test-before-switch on save, new address message | `saveWifiConfig` | ✅ | 7.6 Network | ☑ #515 |
| 13.10 | Fallback networks, forget one | `renderWifiFallbacks`, `forgetWifiNetwork` | ✅ | 7.6 Network | ☑ #515 |
| 13.11 | Wi-Fi country: default (world) or a country, for local channels such as 12 and 13; Apply (#541) | `app/app_settings_system.js`, `index.html` | ❌ | 7.6 Network | ☑ #649 |

## 14. Backup and restore

Legacy: `#view-backup`, `app/app_settings_system.js`. the retired v3 UI: `views/setup/backup.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 14.01 | Download: full bundle, activities, devices, MQTT, Wi-Fi, Ethernet, Bluetooth, BT remote map, web UI auth, Hub id (the Hub id download fails: section 22) | `exportBackupItem` | 🟡 bundle, activities, devices; its "Export Remotes" fails (section 22) | 7.6 Backup | ☑ #516 |
| 14.02 | Restore: type (bundle, activities, devices, mqtt, wifi, ethernet, bluetooth, remote-mapping, auth, hub_id), file or pasted text (`hub_id` fails: section 22) | `#backupImportForm` | 🟡 file or text, no type | 7.6 Backup | ☑ #516 |
| 14.03 | Restore network settings too (off by default), with a warning | `#restoreNetworkCheckbox` | ❌ | 7.6 Backup | ☑ #516 |
| 14.04 | Passwords and keys left out of the full bundle, the devices and MQTT unless a switch includes them, with a warning; a restore says which the Hub kept, which to enter again and which went away (`/export/*?secrets=1`, `docs/API.md` 9.1 and 9.2). The legacy pages download without them and show no list | not in the legacy UI | ❌ | 7.6 Backup | ☑ |
| 14.05 | Encrypted backups to a secret GitHub gist: token and passphrase (kept on the Hub, never shown), automatic daily or weekly (newest 10 kept, only when changed), Back up now with a name (at most 10, never removed by the Hub), the list with restore (into the restore form) and delete, the gist's link, forget; an encrypted file under Restore asks for its passphrase (`docs/API.md` 9.3, `docs/GIST_BACKUP.md`) | not in the legacy UI | ❌ | 7.6 Backup | ☑ |

## 15. Plugins and marketplace

Legacy: `#view-plugins`, `app/app_plugins.js`. the retired v3 UI: `views/setup/plugins.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 15.01 | Installed: Hub storage bar, status (running, stopped, disabled), enable, start, stop, restart, uninstall | `renderInstalledPlugins` | 🟡 no start, no stop | 7.6 Plugins | ☑ #516 |
| 15.02 | Pull a plugin's files again | `renderInstalledPlugins` (`/api/plugins/pull`) | ❌ | 7.6 Plugins | ☑ #516 |
| 15.03 | "Add device" and "Pair with TV" from a plugin card | `renderInstalledPlugins`, `openAddDeviceForPlugin` | ❌ | 7.6 Plugins, 7.5 | ☑ Pair with TV: #516; Add device: #537 |
| 15.04 | Marketplace: catalog, supported devices, install, installed mark, "Update to v{version}", "Needs Harmony-NG {version}" badge in place of Install | `renderMarketplaceCatalog` | ✅ plus a docs link | 7.6 Plugins, 7.6 Updates | ☑ #516; "Update to v{version}" moved to Settings, Updates, after the Hub's, with the rebuild of a plugin built for another platform; the card links there (#922) |
| 15.05 | Install through the browser when the Hub cannot download (fallback) | `installPluginWithFallback` | ✅ | 7.6 Plugins | ☑ #516 |
| 15.06 | Upload an archive; install a dev plugin from a URL | `handlePluginArchiveUpload`, `bindPluginEvents` | ✅ | 7.6 Plugins | ☑ #516 |
| 15.07 | Repositories: add by URL, remove | `renderRepositories` | ✅ | 7.6 Plugins | ☑ #516 |
| 15.08 | Search the installed plugins and the marketplace (name, id, description, author, device type, version), and show the cards in one column | none, new in the new app | ❌ | 7.6 Plugins | ☑ #697 |

## 16. System

Legacy: `#view-system`, `app/app_settings_system.js`, `app/app_hubs_network.js`,
`app/app_remotes_rf.js` (update channel), `app/app_auth_users.js`, `dev_builds.js`, `icon-cache.js`.
the retired v3 UI: `views/setup/system.js`, `views/setup/users.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 16.01 | Hub name | `#hubCustomNameInput` | ❌ | 7.6 Hub | ☑ #507 |
| 16.02 | Time zone (58 zones and auto-detect) | `#hubTimezoneSelect` | ❌ | 7.6 Hub | ☑ #507 |
| 16.03 | Front LED (green, amber, red, off) | `#hubLedModeSelect` | ✅ | ? 7.6 Hub | ☑ #507; off at night between two times (half-hour steps, a time set over the API kept), with "off now" while the window holds (#449, docs/HUB_LED.md) |
| 16.04 | mDNS discovery (`_harmony-ng._tcp`) | `#hubMdnsEnabled` | ✅ | 7.6 Network | ☑ #507 |
| 16.05 | Logitech protocol compatibility | `#hubLegacyEnabled` | ✅ | 7.6 Integrations | ☑ #515 |
| 16.06 | RF and Bluetooth services: state, enable, disable with confirmation | `toggleRfService`, `toggleBtService` | 🟡 the switch acts at once, no confirmation | 7.6 System | ☑ #507 |
| 16.07 | Logs: source (daemon, btstack, rf, network, system), refresh, auto-refresh every 3 s | `refreshLogs` | 🟡 no auto-refresh | 7.6 System | ☑ #507 |
| 16.08 | System info: kernel, firmware, uptime, load, memory, ZRAM state and use | `refreshSystemInfo` | 🟡 firmware, uptime, flash free, installed build; no kernel, load, memory or ZRAM | 7.6 System | ☑ #507 |
| 16.09 | Log level: errors only, default, developer, debug (an on or off switch before #343); Save stays off until the Hub's level is read | `#systemDebugForm`, `#sysLogLevelSelect` | ❌ | ? 7.6 System | ☑ #507 |
| 16.10 | Sign-in on or off; admin user and password | `#systemAuthForm`, `saveWebUiAuth` | 🟡 no on or off switch, no admin edit | 7.6 Users and access | ☑ #514 |
| 16.11 | Users (non-admin): list, add, delete | `loadUserAccounts`, `addNonAdminUser` | ✅ with role | 7.6 Users and access | ☑ #514 |
| 16.12 | Personal access tokens: list, create (name, role), copy once, revoke | `loadPersonalAccessTokens`, `createPersonalAccessToken` | ✅ | 7.6 Users and access | ☑ #514 |
| 16.13 | Log out asks for confirmation, then opens the sign-in dialog | `initAuthUI` | 🟡 no confirmation; the page reloads | 7.7 | ☑ #491 |
| 16.14 | Update mirror URL and GitHub token | `#updateRepo`, `#updateToken` | 🟡 mirror only | 7.6 Updates | ☑ #507; on Settings, Updates, the mirror with its own Save, the token beside the channel (#922) |
| 16.15 | Update channel (stable, beta, nightly, dev) with warnings | `changeUpdateChannel` (`/api/update-channel`) | ❌ | 7.6 Updates | ☑ #507; on Settings, Updates (#922) |
| 16.16 | Development builds: list, choose, refresh, installed build notice | `loadDevBuilds`, `chooseDevBuild` | 🟡 shows the installed build | 7.6 Updates | ☑ #507; on Settings, Updates (#922) |
| 16.17 | Check updates, show versions (Hub, web UI, daemon, commit, build, remotes) | `checkSoftwareUpdate`, `showSoftwareVersions` | 🟡 check only | 7.6 Updates | ☑ #507; on Settings, Updates, Check also reads the plugin catalog again (#922) |
| 16.18 | Install update, follow it, reconnect after the restart | `installSoftwareUpdate`, `watchHubUpdate` | ❌ | 7.6 Updates | ☑ #507; started on Settings, Updates, alone or as the first step of Update all, which reloads the app after the restart and carries on with the remotes and the plugins (#922) |
| 16.19 | Release-bundle-only notice with link | `showBundleNotice` | ❌ | 7.6 Updates | ☑ #507; on the Hub's line of Settings, Updates (#922) |
| 16.20 | 📱 Icon pack: cache state, sync from Hub (native HTTP for Android LAN archives and individual icons), download OTA, clear | `#cardIconCache`, `icon-cache.js` | 🟡 `icons/cache.js`, no card | ? 7.6 App | ☐ waits for the wrapped app and for icons drawn from the cache (the app draws Phosphor icons). No update source publishes the archive (docs/API.md 2.1): the legacy download button only ever gets a 404 |
| 16.21 | USB storage for icons: state, set up, scan, disable | `refreshUsbStorage` | ✅ | ? 7.6 System | ☑ #546 |
| 16.22 | Trigger Home Assistant rediscovery | `rediscoverMqtt` | ❌ | 7.6 Integrations | ☑ #515 |
| 16.23 | Reboot Hub | `rebootHub` | ✅ | 7.6 Hub | ☑ #507 |
| 16.24 | Revert to stock: two steps, type `RESET`, progress; hidden on a Hub running Linux 5 or later, an error answer shown (#396) | `#factoryResetModal`, `setupFactoryResetModal` | ❌ | ? 7.6 System | ☑ #507 |
| 16.25 | NTP server | `#hubNtpServerInput` | ❌ | ? 7.6 Hub | ☑ #507 |
| 16.26 | Kernel driver packages of USB Wi-Fi (Network) and USB storage (System): state, install, remove, update the Hub when they come with a newer system (#444) | `app/app_settings_system.js` `kpkgButton` | ❌ | 7.6 Network, 7.6 System | ☑ #444; the update of the Hub opens Settings, Updates (#922) |

## 17. Hub management

Legacy: `#view-hubs` (native app only), `app/app_hubs_network.js`, `app_token.js`.
the retired v3 UI: `views/setup/hubs.js`.

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 17.01 | 📱 Saved Hubs: active mark, connect, edit, delete. Android normalizes older pasted HTTP addresses on read and matches saved profiles by ID first | `renderHubsList` | 🟡 no edit | 7.6 Hubs | ☑ #514 |
| 17.02 | 📱 Scan the local subnet on port 8089, progress, cancel, add found Hubs | `scanNetwork`, `stopNetworkScan`, `detectLocalIp` | ❌ | 7.6 Hubs, 7.7 | ☑ #514; a wrapped app that reaches only the Hubs chosen lists the Hubs it finds over mDNS instead (`findHubs`) |
| 17.03 | 📱 Add or edit: name, host, port, user and password (optional); test | `openEditHubModal` | 🟡 no user and password | 7.6 Hubs | ☑ #514 |
| 17.04 | 📱 App token per Hub: signs in once, keeps a token, not the password; revokes it when the Hub is removed | `app_token.js` | ❌ | 7.7 | ☑ #514 |
| 17.05 | 📱 First run: with no saved Hub the app starts the network scan by itself | `loadActiveHub` | ❌ | 7.7 | ☑ #514 |

## 18. Shared dialogs

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 18.01 | Confirm and alert dialogs (Esc closes) | `app/app_icons_ui.js` `showConfirm`, `showAlert` | 🟡 `components/confirm.js`; Esc does not close | 8 | ☑ #376 |
| 18.02 | Sign-in dialog (user, password, error) | `#loginModalOverlay` | ✅ `components/login-modal.js` | 7.7 | ☑ #485 |
| 18.03 | Icon picker: search 600+ icons, categories (all, custom, activities, devices, home, commands, settings), loads in batches | `#iconPickerModal`, `renderIconPickerGrid` | 🟡 search, uploaded and stock | 8 | ☑ #618 |
| 18.04 | Custom icon: from a URL or a file, name, resize preview, invert, upload and push to remote, delete | `#customIconUploadSection` | ❌ | ? 8 | ☑ #618 |
| 18.05 | Account check after a switch (accounts or tokens of a removed user) | `decision_dialogs.js` `askToCheck` | ✅ `hub-decisions.js` | 7.6 Users and access | ☑ #514 |
| 18.06 | Device in use | `decision_dialogs.js` | ✅ | 7.5 | ☑ #539 |
| 18.07 | Bluetooth PIN dialog | `bt_pin_dialog.js` | ✅ | 7.6 Bluetooth | ☑ #513 |
| 18.08 | Forget a Bluetooth host | `bt_forget.js` | ✅ | 7.6 Bluetooth | ☑ #513 |
| 18.09 | Form limits: user name, password, Wi-Fi passphrase, device delay | `app/form_limits.js` | 🟡 user and Wi-Fi only | 10.3 | ☑ #514 (user name and password), #515 (Wi-Fi passphrase), #539 (device delays) |
| 18.10 | Account name rule (1–63 bytes of `A-Z a-z 0-9 _ . @ + -`, trimmed), with stored legacy names exempted when updating | `app/form_limits.js`, `app/app_auth_users.js` | ✅ `login-modal.js`, `views/setup/users.js` | 7.6 Users and access | ☑ #599 |

## 19. Background behaviour

| ID | Function | Legacy source | the retired v3 UI | Target | New app |
|---|---|---|---|---|---|
| 19.01 | Health poll; offline after 3 failures; auto-reconnect timer | `pollHubHealth`, `ensureAutoReconnect` | ✅ `utils/connection.js` | 9 | ☑ #374 |
| 19.02 | Re-check when the app comes back to the foreground | `visibilitychange` | ❌ the health poll only | 9 | ☑ #374 |
| 19.03 | WebSocket events: `activity_state`, `activity_progress`, `config_changed`, `rf_status`, `bt_status`, `mqtt_status` | `setupWebSocket`, `onLiveState` | ✅ plus `snapshot` | 9 | ☑ #374 |
| 19.04 | Live refresh that waits while a form is being edited | `isEditingIn`, `redrawWhenEditingEnds` | 🟡 the button map editor keeps its unsaved changes over a live update, the Bluetooth page keeps the focus of the PIN box; no general wait while a form is edited | 9 | ☑ #722 (a screen with unsaved changes keeps them over a live update and says so, with Reload; an edit made while the change is read is kept too, and the change is shown once the form is saved or discarded; fields without changes, searches, the PIN box and the Bluetooth host pages follow the Hub without losing what is typed or the focus) |
| 19.05 | Poll the transition when no WebSocket | `pollActivityTransition` | ❌ WebSocket events only | 9 | ☑ #374, #630 (the poll stops at the first settled state, as the legacy one did; `GET /api/activity` carries no `failedSteps`, so failed steps arrive over the socket only; the Activities tab shows the polled state, the remote shows "unknown" while the socket is down) |
| 19.06 | Redraw on language change, keeping the current choice and unsaved form values | `redrawForLanguage`, `redrawKeepingChoice` | 🟡 rebuilds the view; unsaved values are lost | 13 | ☑ #630 |
| 19.07 | `user` role: only the remote, Devices and activities views; Settings, Network, MQTT, Backup, System, Devices setup, Bluetooth, Remotes and activity editing hidden, and the remote layout's "Save to Hub" (`remote/engine_base.js`) | `switchTab`, `applyRoleRestrictions` | ❌ | 7.6 Users and access | ☑ routes, Settings rows and Users and access: #492, #514; activity editing: #510; Devices setup: #537; "Save to Hub": the web remote's editor is for admins (#642), following the session's role once it is read: #647 |
| 19.08 | Version check against the online release | `checkOnlineVersions` | ❌ | 9 | ☑ #507 (the Hub checks its update source; the app asks it) |
| 19.09 | Sign-in state; 401 opens the sign-in dialog | `checkAuthStatus`, `app_token.js` | ✅ | 7.7 | ☑ #485 |

## 20. API calls only the legacy UI makes

Endpoints the legacy UI calls and the retired v3 UI never does. Each one is a function above that
the retired v3 UI misses.

| Endpoint | Used for |
|---|---|
| `/api/new-device` | device from a template (7.1.05) |
| `/api/device-save`, `/api/command-save` | HTTP and TCP devices and commands (7.4.08, 7.4.09) |
| `/api/device-net-test`, `/api/device-net-pin-forget` | HTTP and TCP test, pinned TLS key (7.4.08) |
| `/api/bt/reconnect` | BT auto-reconnect and delay detection (7.2.10) |
| `/api/remote-scan-stop` | stop the B25 scan (10.02) |
| `/api/plugins/pull` | pull a plugin's files (15.02) |
| `/api/update-channel`, `/api/update-dev-builds` | update channel and development builds (16.15, 16.16) |

The retired v3 UI API client also defines these methods, which the legacy UI calls and no
the retired v3 UI view calls: `applyUpdate`, `blastPronto`, `deleteBtCommand`, `deleteCustomIcon`,
`getBtRemotePairStatus`, `getDeviceCommands`, `getHealth`, `getUiRemoteLayout`, `linkBtDevice`,
`pairBtRemote`, `pullRfConfig`, `saveBtCommand`, `saveDeviceMqtt`, `saveDevicePower`,
`saveRemoteMappings`, `saveSystemAction`, `saveUiRemoteLayout`, `testDeviceMqtt`, `testWifi`,
`unpairBtRemote`, `uploadCustomIcon`. The legacy UI's `runBtScript` has no counterpart. The `api/` modules of
the retired v3 UI can be carried over as they are.

## 21. Only in the retired v3 UI

Functions the retired v3 UI has that the legacy UI does not, to keep in the new app:

| Function | the retired v3 UI source | Target |
|---|---|---|
| IR Lab: send a list of commands to a device with a delay, abort | `views/setup/ir-lab.js` | 7.5 tools (in the new app: #546) |
| RF link statistics per slot (last seen, frames, acked, retries, NAKs) | `views/setup/remote.js` | 7.6 Remotes |
| Remote theme picker | `views/setup/remote-buttons.js` | 7.6 Remotes |
| Where a key's binding comes from (this activity, defaults, inherited, same name, fixed), with "use default" and "nothing" modes; unsaved changes and Revert | `views/setup/remote-buttons.js` | 7.4, ☑ #540 |
| Cancel a starting activity from the transition banner | `views/remote.js` | 7.2 |
| Docs link of a plugin in the marketplace | `views/setup/plugins.js` | 7.6 Plugins |
| User role chosen when creating a user | `views/setup/users.js` | 7.6 Users and access |

## 22. Known bugs

Found while compiling this list. The new app should not copy them.

- **Legacy, Power Off card in the activity list.** Its Turn off button calls
  `this.stopCurrentActivity()` (`app/app_activities_view.js`, `loadActivitiesView`). That
  method exists nowhere in `android-app/`, so the button throws.
- **Legacy, device settings.** Saving a device's details reads `#curDevBtHost`
  (`app/app_events_nav.js`), which `index.html` does not have, so that value is always
  `undefined`. The new app links the host at once, apart from the save (#539).
- **Legacy, Hub id backup.** The Hub id button asks for `/export/hub-id` and the restore type
  sends `hub_id`. The Hub knows `hub_id` only inside the full bundle
  (`payload/source/http_api_backup.c`): the download gets a 404 and ends in the "no saved data"
  toast, the restore gets `400 Import failed`. The new app has no Hub id action of its own: the
  Hub id is downloaded and restored with the full bundle (#516).
- **the retired v3 UI, backup.** "Export Remotes" (`views/setup/backup.js`) asks for
  `/export/remotes`. The Hub has no such target (`payload/source/http_api_backup.c` knows
  `remote-mapping`, `bt_remote_map`, `remote_slotN_map`, `rf_slot_map`, `ui-remote-layout`) and
  answers `404 Export target not found`. The new app offers only the targets the Hub has (#516).

## 23. Dead code

Not reachable in the legacy UI; nothing to port.

- `app/app_lab.js` (Bulk IR test): `switchTab('lab')` still calls `initLabView`, but
  `index.html` has only an empty `#view-lab` and none of the ids its handlers bind to
  (`labRun` and the others). the retired v3 UI's IR Lab replaces it.
- The hidden "compatibility elements" in `index.html` (`#irdbDevice`, `#wizardDevice`,
  `#verifyDevice`, `#verifyCommand`, `#wizardTest`, `#irdbPayload`, `#irdbPrefix`, `#irdbFile`,
  `#irdbParsePaste`, `#wizardProtocol`, `#storedDeviceEditor`, `#wizardVerifyStatus`, `#irdbLog`)
  kept for older code paths.
- Handlers for ids `index.html` no longer has: `hubSelectorBtn`, `navItemMore`, `rfPairBtn`
  (the slot cards use `rfPairSlotNBtn`), and the old dashboard's `btnOvSaveMqtt`,
  `btnOvRefreshHub`, `btnOvRebootHub`.
- API client methods with no caller in the legacy UI: `cancelActivity` and `fetchExportText`
  (the retired v3 UI uses both), `getExportUrl`, `getIconsArchive`, `getWebUiHtml`,
  `ping`, `sendDeviceCommand`.
- The drawer target `firmware` in `applyRoleRestrictions` has no view.
