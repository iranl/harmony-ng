# New app parity report

Roadmap task 5.10 retires the legacy web UI (`android-app/`) and `frontend/` once the new app
(`app/ui`) has every function of [`UI_INVENTORY.md`](UI_INVENTORY.md). This report is the part of
that check that code and CI can do: for each row, the PR that brought it, the automated test that
proves it and how strong that proof is; the cross-cutting sections of the inventory; the design
of [`UI_DESIGN.md`](UI_DESIGN.md) sections 1 to 19; navigation depth; the main journeys, also with
100 ms of round-trip latency. What needs a person or hardware is listed at the end.

Audited on `main` at `31a87ca8` (2026-12-16), brought up to `5f2be404` (2026-12-17): #665,
#703, #704, #705, #706, #707, #708, #711, #713, #714, #716 and #719 change rows of this report,
and #599 adds row 18.10. 265 rows, 255 ticked.

## Method

- **Rows.** Every row was read with its New app cell, then the `app/ui` code that implements it
  and the tests that exercise it (unit and component tests under `src/**`, Playwright specs
  under `tests/e2e`). PR titles were not trusted: each row was checked against the code. Six
  passes covered the sections; findings were sampled and checked again in the code and with
  the mutations below. A row's status:
  - **proven**: a test asserts the behaviour the row describes, all its parts;
  - **weak**: a test exists but leaves a part of the row unasserted (the table says which);
  - **untested**: the code is there, no test reaches it;
  - **wrong**: the function or a part of it is missing and the cell does not say so;
  - **open**: the row is ☐; the table says whether the cell's reason still holds.
- **Mutations.** 21 mutations were made at `31a87ca8`, each removing or breaking one function,
  and the relevant test files run against it:
  - 16 on rows marked proven: 15 were caught (2.1.04 Nynorsk, 2.2.10 sleep timer, 3.14 hold to
    repeat, 6.05 Power Off entry, 7.2.01 maker and model, 7.2.15 device delete, 8.04 PIN, 9.06
    text, 10.06 B25 map save, 13.10 Wi-Fi forget, 14.03 network restore, 15.02 plugin pull,
    16.24 typed word, 19.01 unreachable after 3 probes, a Hub id backup target); one survived:
    the per-slot Unpair left unlocked during an RF update (11.1.06), which the tests of #706
    now catch;
  - 1 on a row first marked weak: the plugin Restart button (15.01) was caught by
    `PluginCard.test.ts`, so 15.01 is proven;
  - 4 on rows marked weak, to confirm the gap: all survived (5.06 storage Refresh, 10.05 Stop
    activity, 11.3.04 copy settings, 12.02 sync topic).
- **Navigation depth.** Taps from one of the four tabs to the control that does the function;
  opening the tab, typing and confirmation dialogs do not count; a passive display counts 0.
- **Cross-cutting sections.** Every path the legacy UI calls (`android-app/src`,
  `android-app/index.html`: 94 paths) was looked up in `app/ui` code and tests; the
  `frontend/` sources of section 21 were compared with the new screens; each bug of section 22
  and each dead item of section 23 was checked in `app/ui`; every export of `app/ui/src` was
  checked for a caller.
- **Journeys and latency.** The full e2e suite (333 tests) was run as it is, then again with
  every fake Hub answer held 100 ms, and 300 ms (a wrapper around `page.route` and
  `context.route` that delays `route.fulfill`; WebSocket frames were not delayed).
- **Reviewers.** Plan 07 asks for two reviewers, one from the legacy side and one from the new
  app. With no second person available, this automated pass and a human pass replace the second
  reviewer: the human pass is still to do (see [Not covered](#not-covered)).

## Summary

| Status | Rows |
|---|---|
| proven | 244 |
| weak | 11 |
| untested | 0 |
| wrong | 0 |
| open | 10 |

No row is wrongly ticked now. 7.2.11, the Bluetooth delay auto-detect, was: the measure never
completed on the page (the sheet reset it as it started), until #704 fixed it. Two cells were out of date and are corrected with this report: 7.4.03
still said the SmartIR air-conditioner picker was left out (7.4.12 brought it in #659), and 9.01
did not say that the automatic target became the Hub's active host picked first.

The 10 open rows, and why they are open:

| Row | Reason | Still holds |
|---|---|---|
| 2.3.01 to 2.3.04 | native or wrapped app (Capacitor detection, haptics, Preferences store, status bar colour) | yes: no native shell yet |
| 3.01 | the no-Hub card has Manage Hubs, no Scan Network | yes |
| 6.16 | transition simulator: waits for the phase 3 engine | yes |
| 7.4.01 | learn without the format choice and the NEC and Harmony code fields | yes; avias8's #695 |
| 9.02 | the keyboard's Home key: `hub_btstack` has no name for it | yes; avias8's #696 |
| 16.20 | icon pack cache: wrapped app, icons drawn from the cache | yes |
| 19.04 | live refresh that waits while a form is edited | partly: the helper (`config-changes.svelte.ts`) is used by four screens, not by device settings, Network, Integrations, Bluetooth, Users; avias8's #698 |

## Rows

Paths are relative to `app/ui/`; `e2e` names a spec under `tests/e2e/`; `›` separates a file from
the names of its tests. Depth in bold is over three.

| ID | Status | PR | Test | Endpoint / fixture | Depth | Evidence |
|---|---|---|---|---|---|---|
| 2.1.01 | proven | #378 | `src/features/shell/AppShell.test.ts` › shows the four tabs and opens Remote on compact screens | – | 0 | Four links in the Primary nav, Remote current. |
| 2.1.02 | proven | #491, #507 | `src/features/settings/SettingsScreen.test.ts` › lists the pages of docs/UI_DESIGN.md 7.6 in order…; › reads the status lines once for an admin… | `/api/status`, `/api/network-status`, `/api/plugins`; `snapshot.ts`, `rfStatus.ts` | 0 | Ordered page links and a status line under each. |
| 2.1.03 | proven | #378 | `AppShell.test.ts` › goes back to the parent of a deep link with no history | – | 1 | Back exists and returns to the parent. |
| 2.1.04 | proven | #631, #654 | `src/features/settings/app/LanguageField.test.ts` › lists System, then the eight languages…; `src/lib/i18n/i18n.test.ts` › persists the choice and sets <html lang> | localStorage | 1 | System plus 8 languages, switch and saved choice. |
| 2.1.05 | proven | #631 | `src/features/shell/hub-status.test.ts` › names the Hub and its connection in words, a link to the Hubs page | WS; `snapshot.ts` | 0 | "Test Hub · connected", link to `#/settings/hubs`. |
| 2.1.06 | proven | #491 | `src/features/settings/users/UsersScreen.test.ts` › shows the signed-in account and its %s role; › signs out only once confirmed | `/api/users` | 1 | User name, Sign out after the confirmation. |
| 2.1.07 | proven | #491 | `UsersScreen.test.ts` › shows the signed-in account and its %s role | session | 1 | "Administrator" / "User" shown. |
| 2.1.08 | proven | #378 | `AppShell.test.ts` › switches layout when the window crosses the expanded breakpoint | – | 0 | Bottom bar and rail swap. |
| 2.1.09 | proven | #378 | `src/lib/router/router.test.ts` › restores a deep route after a reload; › goes back through the browser history… | – | 0 | Reload reopens the route, Back returns. |
| 2.2.01 | proven | #509 | `src/features/shell/ActivityBanner.svelte.test.ts` › starts an activity from its button…; › marks the running activity and turns it off at once… | `/api/activity-start`, `/api/activity-stop`; harness `activity-hub` | 0 | Start and Power Off asserted. |
| 2.2.02 | proven | #509 | `ActivityBanner.svelte.test.ts` › shows a start step by step, the request queued behind it, and cancels it | WS `activity_progress`, `/api/activity-cancel` | 0 | "Step 2 of 3 · TV PowerOn" and the progress bar. |
| 2.2.03 | proven | #507 | `src/features/update/UpdateLayer.test.ts` › blocks the app through install, restart and reconnection, but not the sign-in | `/api/update-status`, WS `update_state` | 0 | Alert dialog through install, unreachable, back. |
| 2.2.04 | proven | #507, #PRNUM | `UpdateLayer.test.ts` › offers Update to an admin…; › hides a version on request…; › has the Hub check when the app opens…; `hub-update.test.ts` › HubUpdate.checkIfStale; `src/lib/services/update.test.ts` › names the next major version… | `/api/update-status`, `/api/update-check` | 0 | New release, kernel notice, next major, per-version hide; found without a click (the Hub's own daily check, `tests/test_ota_autocheck.c`; the open-time check). |
| 2.2.05 | proven | #506 | `src/features/shell/RfBanners.svelte.test.ts` › names the slot waiting for a push, with what changed and Push for an admin | WS `rf_status`, `/api/rf/push-config`; `rfStatus.ts` | 0 | Slot, diff line, push call. |
| 2.2.06 | proven | #506 | `RfBanners.svelte.test.ts` › follows an RF update from the events, over every screen | WS `rf_status`; `rfStatus.ts` | 0 | Percent and progress bar. |
| 2.2.07 | proven | #500 | `src/features/shell/DryRunBanner.svelte.test.ts` › warns while the Hub is in dry run…; › turns it off, then the banner goes | `/api/settings`; `settings.ts` | 0 | Warning and the turn-off POST. |
| 2.2.08 | proven | #631, #378 | `src/features/shell/ConnectionBanner.svelte.test.ts` › keeps Retry on screen and busy while the Hub is asked again… | WS state | 0 | Retry busy then offered again; connecting text. |
| 2.2.09 | proven | #376, #502 | `AppShell.test.ts` › shows the app snackbars in a polite live region until they are dismissed | – | 0 | Live region and dismissal. |
| 2.2.10 | proven | #509, #719 | `ActivityBanner.svelte.test.ts` › sleep timer › starts the timer for a picked delay; › shows the time left as it goes down, and cancels it | `/api/sleep-timer`, WS `sleep_timer`; `sleepTimer.ts` | 1 | Offer, the 15 min–4 h list, start, countdown, cancel. |
| 2.3.01 | open | – | – | – | – | Holds: no native-only cards; the app tells only a wrapped app apart (`platform.ts`). |
| 2.3.02 | open | – | – | – | – | Holds: no haptics. Native shell. |
| 2.3.03 | open | – | – | – | – | Holds: `localStorage` only. Native shell. |
| 2.3.04 | open | – | – | – | – | Holds: no `theme-color` meta. Native shell. |
| 2.3.05 | proven | #631 | `src/features/shell/OutdatedAppDialog.svelte.test.ts` › says to install the newer release…; › lets the app go on, until the Hub asks for a newer version still | `/health` | 0 | Message and Continue anyway asserted. |
| 3.01 | open | – | `src/features/remote/RemoteScreen.svelte.test.ts` › offers to add a Hub when the app has none, and reads nothing | – | 0 | Holds: Manage Hubs, no Scan Network on the card. |
| 3.02 | proven | #509 | `RemoteScreen.svelte.test.ts` › says the Hub does not answer before it ever did; `AppShell.test.ts` › shows the unreachable banner and retries the connection | WS | 0 | Note on Remote, Retry in the shell banner. |
| 3.03 | proven | #509 | `RemoteScreen.svelte.test.ts` › lists the activities to start when everything is off, with their devices | `/api/activity-start` | 0 | One tap starts; a list of rows replaces the tile grid. |
| 3.04 | weak | #538 | `src/features/remote/RunningRemote.svelte.test.ts` › heads the remote with the activity, its devices and Power… | `remote.ts` | 0 | Name asserted; the activity icon (`RunningRemote.svelte:90`) is not. |
| 3.05 | proven | #538, #617 | `RunningRemote.svelte.test.ts` › offers the keyboard and touchpad only with a Bluetooth device; › More keys › searches every command… | `remote.ts` | 0 | Modes only with a BT device; commands and number pad in More keys. |
| 3.06 | proven | #538 | `src/features/remote/keys.test.ts` › takes navigation from the source…; `legacy-layout.test.ts` › makes the grid the legacy engine makes, cell for cell | `remote.ts` | 0 | Default made from the devices. |
| 3.07 | proven | #642 | `RunningRemote.svelte.test.ts` › the on-screen buttons editor › adds a button, saves it to the Hub… | `/api/ui-remote-layout` | 1 | Pencil opens the editor, admins only. |
| 3.08 | proven | #642 | › edits a button in its slot, and goes back to the default layout | `/api/ui-remote-layout` | 2 | Device, command, label asserted. |
| 3.09 | proven | #642 | › adds a button, saves it to the Hub with the other layouts… | `/api/ui-remote-layout` | 2 | Style saved as `accent`. |
| 3.10 | proven | #642 | › adds a button…; › edits a button in its slot… | `/api/ui-remote-layout` | 2 | `holdRepeat` saved; auto text asserted. |
| 3.11 | proven | #642 | › moves and removes buttons around the keypad’s keys, and takes the Hub’s back | `/api/ui-remote-layout` | 3 | Remove and Move up in the saved grid. |
| 3.12 | proven | #642 | same; `src/lib/services/remote-layouts.test.ts` › sends nothing when the others cannot be read… | `/api/ui-remote-layout` | 2 | Save, Take the Hub's back, default, no send on a failed read. |
| 3.13 | proven | #538, #642 | `src/features/remote/layout.test.ts` › keeps the saved buttons in their order, without those whose device or command is gone | `/api/ui-remote-layout` | 0 | Cleaned on load, counted in the editor. |
| 3.14 | proven | #538 | `RunningRemote.svelte.test.ts` › presses a held volume key, repeats it natively, and lets it go; a click is one tap | `/api/ir-send` | 0 | press, hold, release, tap. |
| 3.15 | proven | #538 | › More keys › searches every command of the devices, grouped by device | `/api/ir-send` | 2 | Search, count, groups, send. |
| 3.16 | proven | #538 | › More keys › sends the digits to the device picked, under the name that device gives them | `/api/ir-send` | 1 | Picker and the device's digit name. |
| 3.17 | proven | #617 | `src/features/remote/BtInput.svelte.test.ts` › taps the keys of every block on the host…; › text › types the text on the host… | WS `bt_key`, `bt_text`; `btAck.ts` | 1 | Keys, media, text, Release all, shortcuts. |
| 3.18 | proven | #617 | `BtInput.svelte.test.ts` › holds a key down while it is held, the host repeating it | WS `bt_key` | 1 | down then up. |
| 3.19 | proven | #617 | `BtInput.svelte.test.ts` › falls back to the device’s own command when the key cannot go over Bluetooth; `bt-sender.svelte.test.ts` | `/api/ir-send`; `btAck.ts` | 1 | Fallback, name order, host not connected. |
| 3.20 | proven | #617 | `BtInput.svelte.test.ts` › Touchpad › clicks on a tap; › scrolls in the right-hand strip…; › keeps the speed for the next time | WS `bt_mouse` | 1 | Tap, scroll, buttons, wheel, speed. |
| 3.21 | proven | #617 | `BtInput.svelte.test.ts` › names the target and lets every key go there | `btStatus.ts` | 1 | "Target: Streaming Box". |
| 3.22 | proven | #509 | `ActivityBanner.svelte.test.ts` › marks the running activity and turns it off at once, without asking | `/api/activity-stop` | 0 | No dialog. |
| 3.23 | proven | #642 | `RunningRemote.svelte.test.ts` › moves and removes buttons around the keypad’s keys… | `/api/ui-remote-layout` | 3 | Move up asserted (no drag, as the cell says). |
| 4.01 | proven | #508, #639 | `src/features/devices/DeviceScreen.test.ts` › Remote tab › sends the keypad’s keys straight to the device, outside any activity | `/api/inventory`, `/api/ir-send` | 1 | Device keypad sends. |
| 4.02 | proven | #508 | `src/features/devices/DevicesScreen.test.ts` › leaves out the device hidden from the Devices tab; › says so when every device is hidden | `/api/inventory`; `inventory.ts` | 0 | All three cases. |
| 4.03 | weak | #508, #639, #714 | `DeviceScreen.test.ts` › searches the commands and counts what it keeps; › Remote tab › offers a Bluetooth device’s keyboard and touchpad; › sends a digit of the number pad in More keys to the device | `/api/inventory`, `/api/ui-remote-layout` | 1 | Commands, search, Remote and the device number pad asserted; the touchpad sends are not (shared component, tested on the activity remote). |
| 5.01 | proven | #507 | `src/features/settings/hub/VersionsSection.test.ts` › lists the versions the Hub reports and those of its active remotes | `/api/update-status`; `rfStatus.ts` | 1 | Versions asserted. |
| 5.02 | proven | #507 | `src/features/settings/system/SystemScreen.test.ts` › shows the status, the storage and the system the Hub reports | `/api/system-info` | 1 | Uptime asserted. |
| 5.03 | proven | #507 | `src/features/settings/integrations/IntegrationsScreen.svelte.test.ts` › shows the stored broker and its live state | `/api/mqtt-status`, WS; `mqttStatus.ts` | 0 | Status line and live state. |
| 5.04 | proven | #507 | `SystemScreen.test.ts` › shows the status, the storage and the system the Hub reports | `inventory.ts` | 1 | Device and command counts. |
| 5.05 | proven | #507 | same | `activities.ts` | 1 | "<name> (<id>)". |
| 5.06 | proven | #507, #711 | `SystemScreen.test.ts` › shows the status, the storage and the system the Hub reports; › reads the storage again on its own Refresh | `/api/disk-space` | 1 | Figures and the storage Refresh. |
| 5.07 | proven | #507 | `src/features/settings/status-lines.test.ts` › says what is off, and an update to install; `UpdateSection.test.ts` › checks with the token… | `/api/update-status`, `/api/update-check` | 0 | "Update available" and the check. |
| 5.08 | proven | #507, #651, #711 | `status-lines.test.ts` › sums up each page from the event stream and from what it reads | `snapshot.ts`, `rfStatus.ts`, `btStatus.ts`, `mqttStatus.ts` | 0 | Every badge, the plugin count included. |
| 6.01 | proven | #510, #719 | `src/features/activities/ActivitiesScreen.test.ts` › shows the running activity, what comes next, and turns it off at once | WS `activity_state`, `/api/activities` | 0 | Running card, devices, and the Starting and Stopping badges. |
| 6.02 | proven | #510 | `ActivitiesScreen.test.ts` › says when Refresh cannot read the list again…; › opens the editor, a copy and the Power Off steps | `/api/activities` | 0 | Refresh and New. |
| 6.03 | proven | #510, #714 | `ActivitiesScreen.test.ts` › lists each activity with its devices and step counts, old text steps included | `/api/activities`, `/api/inventory` | 0 | Name, icon, devices, step counts. |
| 6.04 | proven | #510 | `ActivitiesScreen.test.ts` › starts an activity through the activity control…; `tests/e2e/activities.spec.ts` › starts an activity and turns everything off from the list | `/api/activity-start`, `/api/activity-stop` | 1 | Start and Turn off. |
| 6.05 | proven | #510 | `ActivitiesScreen.test.ts` › turns off the running activity from its own row and from Power Off | activity `-1` | 0 | Power Off entry works (legacy bug 22 not copied). |
| 6.06 | proven | #510 | `ActivitiesScreen.test.ts` › changes the icon from the list, saved at once | `/api/activity-save` | 3 | Icon posted at once. |
| 6.07 | proven | #510, #625, #641 | `src/features/activities/ActivityEditorScreen.test.ts` › walks the five steps and saves what was chosen, read back from the Hub | `/api/activity-save`, `/api/rf-mapping-save`; `rfStatus.ts` | 1 | Five steps, Buttons step writes the maps. |
| 6.08 | proven | #510, #641, #714 | `ActivityEditorScreen.test.ts` › saves the display order, a later power-on and the Switched point added back; › takes an icon from the full picker… | `/api/icons` | 1 | Name, icons, display order. |
| 6.09 | proven | #510, #714 | same; › shows in Review only the roles of devices the activity still has | – | 3 | Power on earlier and later, Remove. |
| 6.10 | proven | #510 | › edits a step: tap or hold, hold time, wait, move and delete | `/api/activity-save` | **4** | Both tabs edited and saved. |
| 6.11 | proven | #510, #714 | same; › opens on every step and saves the old text steps back… | `/api/activity-save` | **5** | Hold, delay, a Switched step added and kept. |
| 6.12 | proven | #510 | › edits a step: tap or hold, hold time, wait, move and delete | `/api/activity-save` | **5** | Move and delete in the saved sequence. |
| 6.13 | proven | #616 | › tests the turn-off steps live as edited, without saving them; e2e `activities.spec.ts` › tests the turn-on steps live, as edited and unsaved | `/api/activity-test-sequence` | **5** | Both sequences posted unsaved. |
| 6.14 | proven | #510 | › opens on every step and saves the old text steps back without losing any; `sequence.test.ts` | text steps | 0 | Read and saved back typed. |
| 6.15 | proven | #510 | › deletes the activity once confirmed; e2e › asks before leaving the editor with unsaved changes | `/api/activity-save`, `/api/activity-delete` | **4** | Save, discard guard, delete. |
| 6.16 | open | – | – | – | – | Holds: phase 3 engine. |
| 6.17 | proven | #510 | `ActivitiesScreen.test.ts` › lets the user role run activities, and nothing more; e2e › lets the user role run activities, and not edit them even by address | role | 0 | No New, no menu, editor refused. |
| 7.1.01 | proven | #537, #618 | `src/features/devices/new/DeviceWizardScreen.test.ts` › creates an infrared device…; `draft.test.ts` | `/api/device-save`; `icons.ts` | 2 | Name, maker, model, icons, types. |
| 7.1.02 | proven | #537 | › makes a Combined device of the transports and plugins ticked | `/api/device-save`; `plugins.ts` | 2 | Posted. |
| 7.1.03 | proven | #537 | › installs a plugin type the repositories offer, after asking; › installs nothing when the user declines | `/api/plugins/install` | 3 | Asks first. |
| 7.1.04 | proven | #537, #716 | `DeviceWizardScreen.test.ts` › creates the device with what its pairing found, over the address typed; `PairingSheet.test.ts` | `/api/plugins/pair` | 3 | The paired config merged into the new device. |
| 7.1.05 | proven | #537 | › creates a device from a template, installing the plugin it needs | template catalog fake, `/api/device-save` | 3 | Search, fields, install. |
| 7.1.06 | proven | #609 | `draft.test.ts` › keeps a plugin's sequence one on a Combined device…; `device-templates.test.ts` | `default_commands` macro | 0 | Kept with `stopOnError`. |
| 7.2.01 | proven | #644 | `src/features/devices/DeviceScreen.test.ts` › shows how the device is controlled, its maker and model, and switches to another | `inventory.ts` | 1 | Line and picker. |
| 7.2.02 | proven | #644 | › lists the commands on the Commands tab…; › opens the device's settings for an administrator only | `inventory.ts` | 1 | Tab, Add, gear. |
| 7.2.03 | proven | #539, #704 | `src/features/devices/settings/DeviceSettingsScreen.test.ts` › saves only what changed, then shows what the Hub stored | `/api/device-save` | 3 | Name, maker, model. |
| 7.2.04 | proven | #539, #704 | › converts a device to a combined device after asking…; › adds the plugin transport to a combined device once a plugin is picked | `/api/device-save` | 3 | Convert, transports, plugin switches. |
| 7.2.05 | proven | #539 | e2e `icon-picker.spec.ts` › finds a stock icon by category and search, and saves it as its file | `/api/device-save`, `/api/icons` | 3 | Icon posted. |
| 7.2.06 | proven | #539, #704 | › sends the timings, warm-up and blasters, each held to its limit | `/api/device-save` | 3 | Every delay and repeats, held to their limits. |
| 7.2.07 | proven | #539, #704 | same | `/api/device-save` | 3 | Keep powered on and the power-on delay. |
| 7.2.08 | proven | #539 | › stores the power steps of the mode chosen, and the custom steps edited | `/api/device-save` | 3 | Sequences posted. |
| 7.2.09 | proven | #539, #704 | › saves only what changed, then shows what the Hub stored | `/api/device-save` | 3 | Hide on the remote and Hide in Devices tab. |
| 7.2.10 | proven | #539, #704 | › holds the reconnect wait and duration to the legacy limits, and turns reconnecting off | `/api/device-save`; `btStatus.ts` | 3 | On/off, delay, duration, trigger. |
| 7.2.11 | proven | #539, #704 | › measures the reconnect delay with the wake command, and applies both to the form; › keeps a measure running while the device list is read again; `bt-calibration.svelte.test.ts` › never suggests more than the 60 s the field takes | `/api/bt/reconnect` | **5** | Measure completes on the page and applies; it was broken before #704. |
| 7.2.12 | proven | #539, #704 | › sends the timings, warm-up and blasters, each held to its limit | `/api/device-save` | 3 | The blaster select. |
| 7.2.13 | proven | #539, #704 | › connects a linked host that is not connected; › disconnects the connected host; › unlinks the host after asking | `/api/bt-link-device`, `/api/bt-pairing` | 3 | Link, unlink, pair, connect, disconnect. |
| 7.2.14 | proven | #539 | › edits a plugin device's settings with the plugin's fields, keeping the others | `/api/device-save`; `plugins.ts` | 3 | Config posted. |
| 7.2.15 | proven | #539 | › deletes the device after asking…; › lists what still uses a device the Hub refused to delete… | `/api/device-delete` | 3 | Confirm and in-use dialog. |
| 7.2.16 | proven | #539, #704 | › links to the Bluetooth HID code reference in a new tab | – | 3 | The link. |
| 7.2.17 | proven | #648 | › inputs › adds an input…; `device-inputs.test.ts` | `/api/device-save` | 3 | Add, check, 32 cap, HA read-only. |
| 7.3.01 | proven | #545 | `DeviceScreen.test.ts` › searches the commands and counts what it keeps | harness `devices-tab` | 2 | Count and filter. |
| 7.3.02 | proven | #545 | › lists the commands on the Commands tab and sends one…; `CommandEditor.test.ts` › deletes a command once confirmed | `/api/ir-send`, `/api/command-delete` | **4** | Send, edit, delete. |
| 7.3.03 | proven | #545 | `CommandEditor.test.ts` › saves an infrared command with its code, repeats, port and hold behaviour | `/api/command-save` | 3 | All fields and test. |
| 7.3.04 | proven | #615 | `DeviceScreen.test.ts` › shows the commands of the transport picked…; e2e `devices.spec.ts` › edits a combined device’s command on the transport picked | – | 3 | Filter and Add href. |
| 7.3.05 | proven | #615 | › lights the IR badge of a plugin command while its alternative is on | plugin device | 2 | Badge follows. |
| 7.3.06 | proven | #545 | `CommandEditor.test.ts` › saves an infrared command…; `DeviceScreen.test.ts` › names a sequence and an overridden hold behaviour… | `/api/command-save` | **4** | `commandClass` saved and shown. |
| 7.4.01 | open | #628 | `src/features/devices/add/AddCommandScreen.test.ts` › learns a press, shows its code and what it is, tests and saves it | `/api/capture`, `/api/ir-test-learned`; `ir.ts` | 3 | Holds: no format choice; the Hub gives no NEC or Harmony code. |
| 7.4.02 | proven | #628 | › reads the archive only once asked…; › sends a command once, and imports those picked… | `harmonyArchive.ts`; `/api/commands-batch` | **4** | Maker, model, specs, filter, test, import. |
| 7.4.03 | weak | #643 | › opens a file, tests a command, and imports those the Hub can send; `ir-files.test.ts` | `communityIr.ts`; `/api/commands-batch` | **4** | Flipper, irdb, SmartIR on the screen; LIRC only in the parser. |
| 7.4.04 | proven | #643 | › blasts a pasted code, then saves it under a name the slot does not have | `/api/ir-send`, `/api/command-save` | **4** | Pronto, timings, test, save. |
| 7.4.05 | proven | #621 | › marks the keys the device has…; › taps a key on the device's host…; e2e `devices.spec.ts` › adds a Bluetooth key and an MQTT command from the creators | WS `bt_key`; `btAck.ts` | 3 | Filter, test, add. |
| 7.4.06 | proven | #621, #703 | `AddCommandScreen.test.ts` › runs it on the device’s host a step at a time, as it would be saved; › starts from a suggestion and tests it; e2e `devices.spec.ts` › tests a Bluetooth script from the custom code, then saves it | WS `bt_key`, `bt_text` | **4** | Code and script tested on the host, then saved. |
| 7.4.07 | proven | #621 | › previews the topic and pulse, test-publishes and saves the command | `/api/device-mqtt-test`; `mqttStatus.ts` | 3 | Preview, test, save. |
| 7.4.08 | weak | #624 | › saves the connection, keeps a secret left empty…; › forgets a pinned key…; `net.test.ts` | `/api/device-save`, `/api/device-net-test`, `/api/device-net-pin-forget` | 3 | All but TLS `insecure` and auth `none` (`net.ts:47-48`). |
| 7.4.09 | proven | #624 | › saves an HTTP command, then runs it by name; › saves a combined device's TCP connection… | `/api/command-save` | 3 | HTTP and TCP. |
| 7.4.10 | proven | #626, #609 | › lists the plugin's catalogue…; › adds a sequence of the plugin with its steps… | `/api/plugins`; `plugins.ts` | 3 | One, all, sequence. |
| 7.4.11 | proven | #626 | › saves a custom action for the device's plugin, then sends it | `/api/command-save` | **4** | Save and test. |
| 7.4.12 | proven | #659 | › picks an air conditioner's codes by mode, fan speed, swing and temperature; `climate.test.ts` | `communityIr.ts` | **≈7** | Community tab > database > search > file > picker. |
| 7.4.13 | proven | #508, #609 | `src/features/devices/MacroEditor.test.ts` › creates a sequence across transports… | `/api/command-save` | 3 | Steps, 32 cap, `stopOnError`. |
| 8.01 | proven | #513, #713 | `BluetoothScreen.svelte.test.ts` › shows the stack, the connected host…; › reads the state again on Refresh, and says when that fails | `/api/bt-status`; `btStatus.ts` | 1 | State and Refresh. |
| 8.02 | proven | #513, #713 | › shows the keyboard link and the Bluetooth remote as the Hub pushes them | `btStatus.ts` | 1 | Host, keyboard link, BLE remote state. |
| 8.03 | proven | #513 | › starts pairing for the chosen device, profile and pages, then stops it; › pairs as a PlayStation 3… | `/api/bt-pairing`, `/api/bt-disconnect` | 2 | All parts. |
| 8.04 | proven | #513 | › asks for the PIN a host waits for, checks it and sends it | `/api/bt-pairing-pin` | 1 | Send, check, cancel, refused. |
| 8.05 | proven | #513 | › connects, disconnects and changes the pages of each host; › forgets a host only once confirmed | `/api/bt-connect`, `/api/bt-forget-host` | 2 | All parts. |
| 8.06 | proven | #513 | › logs the pushed changes and the failed requests, and clears the log | WS `bt_status` | 1 | Log and Clear. |
| 8.07 | proven | #513 | › starts pairing… (pushed state) | WS `bt_status` | 0 | Pushed event updates the page. |
| 8.08 | proven | #513, #539 | › sends changed pages with the next Connect…; `DeviceSettingsScreen.test.ts` › pairs a new host for this device… | `/api/bt-pairing`, `/api/bt-connect` | 2 | Pages at pairing and per host. |
| 9.01 | proven | #617, #622 | `src/features/devices/tools/BtKeyboardScreen.svelte.test.ts` › sends to the connected host first, always by its address, then to the host picked | WS `bt_key` | 1 | Picker and Release all; automatic is the active host picked first, as the cell now says. |
| 9.02 | open | #617 | `src/features/remote/bt-keys.test.ts` › has the full keyboard… | WS `bt_key` | 1 | Holds: no Home key in `hub_btstack`. |
| 9.03 | proven | #617, #713 | `BtInput.svelte.test.ts` › taps the keys of every block on the host, and says the last one | WS `bt_key` | 1 | Up, OK, Back, Home, Menu pressed. |
| 9.04 | proven | #617, #713 | same; › sends the quick shortcuts as keys | WS `bt_key` | 1 | Every media key pressed. |
| 9.05 | weak | #617 | › moves by the drag times the speed…; › clicks each button | WS `bt_mouse` | 1 | All but the ripple (cosmetic). |
| 9.06 | proven | #617 | › sends with Enter, keeps what was typed while it was on its way, and Clear empties it | WS `bt_text` | 1 | Send, Clear. |
| 9.07 | proven | #622, #713 | `BtKeyboardScreen.svelte.test.ts` › runs a macro on the host picked…; › stops a running macro on Stop, before its next step | WS `bt_key`, `bt_text` | 1 | TEXT, KEY, WAIT, gap, Run and Stop. |
| 9.08 | proven | #622 | › saves the macro as a command of the device chosen… | `/bt/command` | 1 | Saved. |
| 9.09 | proven | #622 | › lists the saved macros: a tap opens one, delete asks first | `/api/command-delete` | 1 | List and delete. |
| 10.01 | proven | #513 | `src/features/settings/bt-remote/BtRemoteScreen.svelte.test.ts` › shows the paired remote, its link and its state | `/api/remote-status` | 2 | Name, address, state. |
| 10.02 | proven | #513, #686 | › scans, stops the scan, and pairs the remote chosen; e2e `bluetooth.spec.ts` › pairs the Bluetooth remote… | `/api/remote-scan`, `/api/remote-scan-stop`, `/api/remote-pair` | 3 | Scan, stop, pair, unpair. |
| 10.03 | proven | #513 | › draws the 38 keys, each saying what it does in the activity chosen | `activities.ts` | 3 | Context switch. |
| 10.04 | proven | #513 | same; `b25-keys.test.ts` | – | 2 | 38 hotspots. |
| 10.05 | proven | #513, #707 | `BtRemoteScreen.svelte.test.ts` › maps keys to a device command, an activity and Turn off, then saves and reads back | `/api/remote-mapping-save` | 3 | Device command, start and stop activity, clear. |
| 10.06 | proven | #513 | same; e2e `bluetooth.spec.ts` › pairs the Bluetooth remote, maps its keys and saves the map | `/api/remote-mapping-save` | 3 | Body and read-back. |
| 10.07 | proven | #513 | › auto-maps a device for the activity, to review before saving | – | 3 (**4** with a device to pick) | Mapped, nothing saved. |
| 10.08 | proven | #513, #707 | › clears every key in the editor once confirmed, and saves the empty map | – | 3 | Cleared and saved. |
| 11.1.01 | proven | #506 | `src/features/settings/remotes/RemotesScreen.svelte.test.ts` › turns the RF service on when it is off | `/api/services`, `/api/services/rf-toggle`; `rfStatus.ts` | 2 | Turn on posts `{enable:true}`; banner goes once RF is on. |
| 11.1.02 | proven | #506 | `RemotesScreen.svelte.test.ts` › shows the receiver and one card per slot, paired or empty | `/api/rf/status`, WS `rf_status`; `rfStatus.ts` | 1 | Firmware, Hub address, pairing state. |
| 11.1.03 | proven | #506, #706 | `RemotesScreen.svelte.test.ts` › shows the receiver and one card per slot, paired or empty; e2e `rf-remotes.spec.ts` › pairs, updates and unpairs the remotes of the Hub | `rfStatus.ts`; `support/rf-hub.ts` | 1 | Six cards, product, firmware, config, battery, sync and the slot's RF address. |
| 11.1.04 | proven | #506, #706 | `RemotesScreen.svelte.test.ts` › pairs into the chosen slot…; › wakes, puts to sleep and pulls…; › unpairs a remote and every remote only once confirmed | `/api/rf/pair`, `/api/rf/pull-config`, `/api/rf/unpair` | 3 | Pair, pull, Settings link, a confirmed per-slot Unpair (`unpair?slot=1`) and the card's Refresh. |
| 11.1.05 | proven | #506 | `RemotesScreen.svelte.test.ts` › pairs into the chosen slot and cancels the pairing window; › unpairs a remote and every remote only once confirmed | `/api/rf/stop-pair`, `/api/rf/unpair?slot=0` | 2 | Cancel, Unpair all, Refresh. |
| 11.1.06 | proven | #506, #706 | `RemotesScreen.svelte.test.ts` › starts an offered update, follows it and locks the other RF actions meanwhile | `/api/rf/ota-start`, WS `rf_status.ota` | 2 | Progress, the aborted state, and the locks of pair, unpair all, push, sync and every card's Unpair, Wake, Sleep and Get its settings. |
| 11.1.07 | proven | #506 | `RemotesScreen.svelte.test.ts` › wakes, puts to sleep and pulls the settings of a remote from its menu | `/api/rf/pull-config` | 3 | Confirmed, then posted. |
| 11.1.08 | proven | #506, #719 | `RemotesScreen.svelte.test.ts` › pushes the settings to the remotes from its own button, then reads the status again; e2e `rf-remotes.spec.ts` › pushes pending remote settings from the banner | `/api/rf/push-config` | 1 | The page's Push and the banner's. |
| 11.2.01 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Language, Hebrew included shown, changed on the page and posted under all its names. |
| 11.2.02 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Confirm activity shown, changed on the page and posted under all its names. |
| 11.2.03 | proven | #506 | `RemoteSettingsScreen.svelte.test.ts` › turns headless mode on only after two confirmations; `rf-remotes.spec.ts` › saves the settings of a remote, headless only after two confirmations | `/api/rf/remote-config` | 2 | Two dialogs, `no_screen:1`. |
| 11.2.04 | proven | #506 | `RemoteSettingsScreen.svelte.test.ts` › shows what the Hub stores… | remote-config | 2 | Value, fallback, Brighter. |
| 11.2.05 | proven | #506 | same | remote-config | 2 | Stored timeout shown. |
| 11.2.06 | proven | #506 | same; `remote-config.test.ts` › reads the snake_case… | remote-config | 2 | Read and written. |
| 11.2.07 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Night start and end shown, changed on the page and posted under all its names. |
| 11.2.08 | proven | #506 | › keeps the home layout a list while the physical buttons navigate | remote-config | 2 | Theme, layout and the lock. |
| 11.2.09 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Touchscreen, capacitive buttons, sensitivity shown, changed on the page and posted under all its names. |
| 11.2.10 | proven | #506 | › keeps the home layout a list while the physical buttons navigate | remote-config | 2 | Switch and its effect. |
| 11.2.11 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Wake on motion shown, changed on the page and posted under all its names. |
| 11.2.12 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Debug logging shown, changed on the page and posted under all its names. |
| 11.2.13 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | its switch shown, changed on the page and posted under all its names. |
| 11.2.14 | proven | #506, #706 | `RemoteSettingsScreen.svelte.test.ts` › sends each setting changed on the page under all its names | `/api/rf/remote-config`; `rfRemoteConfig.ts` | 2 | Text size shown, changed on the page and posted under all its names. |
| 11.2.15 | proven | #506 | › saves the key ACK and the long and double press timings… | `/api/rf/remote-config` | 2 | `key_ack_enabled:0` posted. |
| 11.3.01 | proven | #540 | `RemoteButtonsScreen.svelte.test.ts` › says when no remote is paired, and still sets up the slot | `rfStatus.ts` | 2 | Banner. |
| 11.3.02 | proven | #540 | › keeps the activity when another slot is picked; `rf-mapping.spec.ts` › copies a slot… | `/api/rf-mapping` | 3 | Slot navigation. |
| 11.3.03 | proven | #540 | › opens on the activity the address names…; `rf-mapping.spec.ts` › adds, edits and orders… | rf-mapping | 3 | Activity picker with Off, device page. |
| 11.3.04 | weak | #540 | › copies another slot's mappings to this one…; › copies to a remote without a screen as one | `/api/rf-mapping-copy` | 3 | Only `copyMappings:true, copySettings:false`; copying settings and the screenless hiding (`CopySlotSheet.svelte:36-49`) are not asserted. |
| 11.3.05 | proven | #540 | › binds a key in an activity, saves the map…; › pushes to the remote only what the Hub stored | `/api/rf-mapping-save`, `/api/rf/push-config` | 3 | Save and Push. |
| 11.3.06 | weak | #540 | `remote-drawings.test.ts` › names every key of every picture… | – | 2 | No test pins the touch remote's key list (`remote-drawings.ts:78`); removing a key fails nothing. |
| 11.3.07 | proven | #540 | › loads the screen renderer only when the preview is opened; `rf-mapping.spec.ts` › loads the screen renderer only when the preview opens, and once | `/assets/remote_preview.js` | 3 | Loaded on demand. |
| 11.3.08 | weak | #540 | › shows a Companion's keys…; › binds a Smart Keyboard's typing keys… | – | 2 | Companion activity keys (`remote-drawings.ts:313-316`) and the Smart Control picture never asserted. |
| 11.3.09 | proven | #540 | › shows the number pad and the gesture note of a running activity on a touch remote | rf-mapping | 2 | Absent in Off, present in an activity. |
| 11.3.10 | proven | #540 | › loads the screen renderer only when the preview is opened | – | **4** | Views follow; Settings > Remotes > Button map > Show the screen > tab. |
| 11.3.11 | proven | #540 | › keeps the keys of physical navigation out of reach | remote-config | 2 | aria-disabled, note. |
| 11.3.12 | proven | #540 | › shows each key with what it does…; `button-map.test.ts`; `binding-source.test.ts` | `/api/rf-mapping-save` | 3 | All action kinds and inheritance. |
| 11.3.13 | proven | #540 | › keeps a stored script the Hub does not run, until the key is changed | rf-mapping-save | 3 | Read-only note, kept on save. |
| 11.3.14 | proven | #619, #641 | `ScreenButtonList.svelte.test.ts` › adds a button named after its command…; `rf-mapping.spec.ts` › adds, edits and orders… | rf-mapping-save | 3 | Add, label, move, remove, icon. |
| 11.3.15 | proven | #540 | › previews a preset before binding its keys in the shown activity only | rf-mapping-save | 3 | Preview and saved body. |
| 11.3.16 | proven | #540 | `presets.test.ts` › binds the number keys, the dash and Enter | – | 3 | Preset logic; same sheet as 11.3.15. |
| 11.3.17 | proven | #540, #647 | › binds the gestures of a running activity on a remote that has the gesture screen | `rfStatus.ts` | 3 | Five boxes, saved under the activity. |
| 11.3.18 | proven | #658 | › clears the map in the editor once confirmed, for Save to write | rf-mapping-save | 3 | Cancel keeps, Save writes empty. |
| 11.3.19 | proven | #506, #619 | `button-map.test.ts` › reads the sleep minutes a number field gives…; `ScreenButtonList` › makes a sleep timer button… | rf-mapping-save | 3 | 0–240, keys and screen buttons. |
| 11.3.20 | weak | #540 | `binding-source.test.ts` › sends a number key to the activity's number pad device | – | 2 | Resolution only; the switch and device select (`RemoteKeysView.svelte:137-150`) never used. |
| 11.3.21 | proven | #540, #661 | › edits a running activity's favourites…; `ScreenButtonList` › edits an activity's favourites grid… | rf-mapping-save | 3 (**4** with several remotes) | On/off, add, 48 cap. |
| 11.3.22 | proven | #619 | `ScreenButtonList.svelte.test.ts` › edits a button's label, width and confirmation in its place | rf-mapping-save | 3 | width, confirm, iconOnly. |
| 11.3.23 | proven | #506, #540 | › keeps what a key inherits through an edit of one of its presses; › saves a change of a key's timing alone | rf-mapping-save | **4** | Long/double press; key > Long press tab. |
| 11.3.24 | weak | #540, #658 | › creates a key layer…; › renames a key layer…; `button-map.test.ts` › takes the layer names the Hub takes… | rf-mapping-save | **4** | Create, rename asserted; the Delete button (`ButtonMapContext.svelte:125`) and the Toggle Key Layer fields (`BindingEditor.svelte:236-246`) model only. |
| 12.01 | proven | #515, #709 | `src/features/settings/integrations/IntegrationsScreen.svelte.test.ts` › saves what changed, keeps the stored password unless one is typed…; › saves the switches, the port, the client id and the discovery prefix; › never sends an emptied client id, which the Hub would ignore; › keeps %s from being saved as %j; `mqtt-form.test.ts` | `/api/mqtt-status`, `/api/mqtt-save` | 1 | Enabled, port, client id, discovery prefix and HA discovery saved, trimmed; an emptied client id not sent; the address, port, client id and prefix rules. |
| 12.02 | proven | #515, #709 | › lists the topics and the script under the stored base topic | – | 2 | Every topic in full under a stored base topic other than the default, the seven retained ones, and the `bt` and `rf` texts. The legacy guide's `channel/set` and `state` are left out: the Hub has no `channel/set` topic, and `state` is only among the old topics it clears (`hub_mqtt.c:481`). |
| 12.03 | proven | #515 | same; `home-assistant.test.ts` | – | 2 | Script under the base topic. |
| 12.04 | proven | #515, #716 | `ActionBuilder.test.ts` › holds each key as long as set, up to the 10 s the script takes, in the step and the test; e2e `network-integrations.spec.ts` › builds a Home Assistant action… | WS `send_command` | 1 | Queue, delay, hold, indent, YAML, test. |
| 12.05 | proven | #515 | › shows the stored broker and its live state | WS `mqtt_status` | 0 | Pushed state. |
| 13.01 | proven | #515, #710 | `src/features/settings/network/NetworkScreen.test.ts` › shows the state, ifconfig and the routes | `/api/network-status`; `network.ts` | 1 | Connection, IP, adapters, netmask, gateway, MAC, USB port mode. |
| 13.02 | proven | #515 | same | `/api/network-status`, `/api/system-info` | 2 | Both blocks. |
| 13.03 | proven | #515 | › says where the Hub goes before it applies a static address; e2e `network-integrations.spec.ts` › applies a static address… | `/api/ethernet-save` | 2 | Body and read-back. |
| 13.04 | proven | #515, #710 | › restarts the Hub itself after an Ethernet save, which never does; › turns the USB Wi-Fi adapter on, and says when the Hub found none; › says when the USB Wi-Fi adapter is the Hub’s Wi-Fi | `/api/ethernet-save` | 2 | USB Wi-Fi setup switch; the adapter switch saved, and its text from the stored setting: not found, in use. |
| 13.05 | proven | #515, #710 | › keeps the stored password when none is typed / › restarts the Hub itself…; › saves the Wi-Fi network and restarts the Hub after asking | `/api/ethernet-save`, `/api/wifi-save`, `/api/system-action` | 2 | Wi-Fi Save and restart: asks first, one `/api/wifi-save` with `apply: "reboot"`, the restart notice. |
| 13.06 | proven | #515, #710 | › fills the Wi-Fi form from a scan…; `network-form.test.ts` | `/api/wifi-scan` | 2 | Scan and pick; the signal text, strong and weak. |
| 13.07 | proven | #515 | › keeps the stored password when none is typed | `/api/wifi-save` | 2 | SSID, keep, hidden, open. |
| 13.08 | proven | #515 | › reads no answer to a switch as a move, and a refusal as a failure | `/api/wifi-test` | 2 | Both outcomes. |
| 13.09 | proven | #515 | › fills the Wi-Fi form from a scan and switches after the Hub's test | `/api/wifi-save` | 2 | Dialog, snackbar, lost answer. |
| 13.10 | proven | #515 | › forgets a fallback network after asking…; e2e › switches Wi-Fi from a scan… | `/api/wifi-forget` | 2 | List, confirm, POST. |
| 13.11 | proven | #649 | › applies the Wi-Fi country alone…; e2e › sets the Wi-Fi country… | `/api/wifi-country` | 2 | Pick, apply, refusal. |
| 14.01 | proven | #516 | `src/features/settings/backup/BackupScreen.test.ts` › downloads each backup under the Hub file name, and offers no Hub id of its own | `/export/*`; `backup.ts` | 2 | Nine targets, names, content. |
| 14.02 | proven | #516, #708 | `BackupScreen.test.ts` › restores pasted devices on their own…; › restores the MQTT settings from their own file; › sends pasted Wi-Fi text as it is, after the network warning | `/import` | 2 | Bundle, single types, pasted text. |
| 14.03 | proven | #516 | › restores the network only with the option, after its warning; e2e `plugins-backup.spec.ts` | `/import` | 2 | `restore_network` only with the switch. |
| 15.01 | proven | #516 | `src/features/settings/plugins/PluginsScreen.test.ts` › runs the lifecycle actions and reads the list again; `PluginCard.test.ts` › is usable again when reading the list back fails after an action | `/api/plugins/action` | 2 | Storage, states, start, stop, disable, restart, uninstall; the restart mutation fails `PluginCard.test.ts`. |
| 15.02 | proven | #516 | › runs the lifecycle actions and reads the list again | `/api/plugins/pull` | 2 | Body and re-read. |
| 15.03 | proven | #516, #537 | › adds a device of the plugin type from its card…; › pairs with the code the device shows | `/api/plugins/pair` | 2 | Link and PIN pairing. |
| 15.04 | weak | #516 | › reads the catalog once opened and offers what each entry allows | `/api/plugins/marketplace` | 2 | The "Supports {type}" line (`MarketplacePanel.svelte:97-102`) not asserted. |
| 15.05 | proven | #516 | › installs, falls back to the browser download… | `/api/plugins/install` | 3 | 502 fallback with checksum. |
| 15.06 | proven | #516 | › uploads a .tar.gz as a dev install…; › installs a development plugin from a URL | `/api/plugins/install` | 2 | Body and checks. |
| 15.07 | proven | #516 | › adds a repository by URL and removes one once confirmed | `/api/plugins/repositories` | 3 | Add, remove. |
| 16.01 | proven | #507 | `src/features/settings/hub/HubScreen.test.ts` › saves only what changed, then shows what the Hub stored | `/api/settings`; `settings.ts` | 2 | Name. |
| 16.02 | proven | #507 | › keeps a zone set elsewhere, and takes this device's zone on request | `/api/settings` | 2 | Zone. |
| 16.03 | proven | #507 | › saves only what changed…; `hub-form.test.ts` | `/api/settings` | 2 | LED mode. |
| 16.04 | proven | #507 | `src/features/settings/DiscoverySwitch.test.ts` › saves at once and says so | `/api/settings` | 2 | mDNS. |
| 16.05 | proven | #515 | `IntegrationsScreen.svelte.test.ts` › turns the Logitech-compatible mode on at once | `/api/settings` | 2 | POST. |
| 16.06 | proven | #507 | `SystemScreen.test.ts` › turns a service off only after a confirmation that says what stops | `/api/services/*-toggle` | 2 | Both toggles. |
| 16.07 | proven | #507 | › reads the chosen source, and again every few seconds only while auto refresh is on | `/api/logs` | 2 | Source, refresh, timer. |
| 16.08 | proven | #507, #711 | `SystemScreen.test.ts` › shows the status, the storage and the system the Hub reports | `/api/system-info` | 1 | Every row, firmware and memory included. |
| 16.09 | proven | #507, #711 | › changes the log detail…; › offers the log detail only once the Hub has said its level | `/api/system-action` | 2 | Change, refusal, level unknown. |
| 16.10 | proven | #514 | `SignInSection.test.ts` › turns sign-in on with an admin password…; › turns sign-in off only once confirmed | `/api/system-action` | 2 | On, off, password. |
| 16.11 | proven | #514 | `AccountsSection.test.ts` › adds an account with the role chosen… | `/api/users` | 2 | Add, delete. |
| 16.12 | proven | #514 | `TokensSection.test.ts` › makes a token with the role chosen and shows it once… | `/api/auth/tokens` | 2 | List, make, revoke. |
| 16.13 | proven | #491 | e2e `sign-in.spec.ts` › signs out from Settings, Users and access, after a confirmation | logout | 2 | Confirm then sign-in. |
| 16.14 | proven | #507, #711 | `HubScreen.test.ts` › saves a mirror as the Hub reads it, and refuses an address it would not take; `UpdateSection.test.ts` › checks with the token… | `/api/update-check`, `/api/settings` | 2 | Mirror saved and checked, token. |
| 16.15 | proven | #507 | › asks before following beta, and goes back to the Hub's channel on Cancel | `/api/update-channel` | 2 | Warning, POST. |
| 16.16 | proven | #507, #711 | `UpdateSection.test.ts` › follows a picked pull request build after a confirmation; › reads the build list again on its Refresh; › names the development build installed, with its commit | `/api/update-dev-builds`, `/api/update-channel` | **4** | List, Refresh, pick, installed build. |
| 16.17 | proven | #507, #711 | `VersionsSection.test.ts` › lists the versions the Hub reports and those of its active remotes | `/api/update-status` | 2 | Every version, build time included. |
| 16.18 | proven | #507 | `src/features/update/hub-update.test.ts` › asks before installing, then follows…; e2e `hub-system.spec.ts` › installs, blocks the app… | `/api/update-apply` | 1 | End to end. |
| 16.19 | proven | #507 | `UpdateSection.test.ts` › points a version that needs the release bundle to its release page… | `/api/update-status` | 1 | Notice, no Install. |
| 16.20 | open | – | – | – | – | Holds: no icon cache; wrapped app. |
| 16.21 | proven | #546 | `UsbStorageSection.test.ts` › scans for sticks…; › erases a stick only after a destructive confirmation… | `/api/usb-storage` | 2 | Scan, set-up, disable. |
| 16.22 | proven | #515 | `IntegrationsScreen.svelte.test.ts` › asks the Hub to publish its entities again only while the broker is connected | `/api/system-action` | 2 | POST, disabled when down. |
| 16.23 | proven | #507 | `HubScreen.test.ts` › restarts the Hub after a confirmation | `/api/system-action` | 2 | Confirm, POST. |
| 16.24 | proven | #507 | `SystemScreen.test.ts` › reverts after the warning and the typed word | `/api/system-action` | 2 | Two steps, RESET. |
| 16.25 | proven | #507 | `HubScreen.test.ts` › keeps the input when the Hub refuses, with its message | `/api/settings` | 2 | Validation, refusal. |
| 16.26 | proven | #444 | `KernelPackagesPanel.test.ts` › an adapter without its drivers: Install… | `/api/kernel-packages` | 2 | Install, remove, update. |
| 17.01 | proven | #514 | `HubsScreen.test.ts` › marks the active Hub, and connects to another; e2e `hubs.spec.ts` › adds a Hub with an app token… | localStorage | 2 | Active, connect, edit, delete. The Android app's reading of its older saved profiles (#672) does not apply: the app keeps its own list, by id, and leaves out an entry whose address is not normal. |
| 17.02 | proven | #514 | `hub-scan.svelte.test.ts` › lists the Hubs of the subnet…; e2e › finds a test Hub on the network… | `:8089` probe | 2 | Progress, cancel, add. |
| 17.03 | proven | #514 | `HubsScreen.test.ts` › asks for both a user name and a password, or neither | `/api/auth/me` | 2 | Fields, Test. |
| 17.04 | proven | #514 | `saved-hub-form.test.ts` › adds a Hub with an app token made from the password, which is not kept | `/api/auth/tokens` | 0 | Token kept, password not. |
| 17.05 | proven | #514 | `ConnectScreen.test.ts` › searches the network by itself on the first run… | `:8089` | 0 | First-run scan. |
| 18.01 | proven | #376 | `src/lib/components/Dialog.test.ts` › calls cancel on Escape without confirming | – | 0 | Esc cancels a confirm and an alert. |
| 18.02 | proven | #485 | e2e `sign-in.spec.ts` › signs in over the current screen, then keeps the session after a reload | `/api/auth/token`, `/api/auth/me` | 0 | Fields, wrong-password alert, sign-in. |
| 18.03 | proven | #618 | `src/lib/components/IconPicker.test.ts` › filters by category and search…; › shows the icons in batches of 48… | `/api/icons`, `/api/custom-icons` | 2 | Search, categories, batches, >600 icons. |
| 18.04 | proven | #618 | `src/lib/components/CustomIconForm.test.ts` › fetches an address through the Hub only when asked, then uploads the resized icon | `/api/custom-icons` | 3 | URL, file, preview, invert, upload, delete. |
| 18.05 | proven | #514 | e2e `users.spec.ts` › turns sign-in on, stays signed in, and offers the accounts and tokens to check | fake Hub | 2 | Check dialog lists accounts and tokens. |
| 18.06 | proven | #539 | `DeviceSettingsScreen.test.ts` › lists what still uses a device the Hub refused to delete…; e2e `device-settings.spec.ts` | `/api/device-delete` 409 | 3 (+confirm) | Dialog with links. |
| 18.07 | proven | #513 | `BluetoothScreen.svelte.test.ts` › asks for the PIN a host waits for, checks it and sends it | `/api/bt-pairing-pin` | 2 | 1–16 digits, send, cancel. |
| 18.08 | proven | #513 | › forgets a host only once confirmed; e2e `bluetooth.spec.ts` | `/api/bt-forget-host` | 3 | Nothing before the confirmation. |
| 18.09 | proven | #514, #515, #539, #704 | `credentials.test.ts`; `network-form.test.ts`; `DeviceSettingsScreen.test.ts` › sends the timings, warm-up and blasters, each held to its limit | – | 2 | Names, passwords, Wi-Fi and the device delay cap. |
| 18.10 | proven | #599 | `credentials.test.ts` › takes an account name under 64 bytes of letters, digits and . _ @ + -; `AccountsSection.test.ts` › never overwrites an account of the same name, nor sends a name the Hub cannot keep; `SignInSection.test.ts` › changes the password of an admin whose stored name breaks the name rule | `/api/users` | 2 | The rule, and a stored name outside it kept when updating. |
| 19.01 | proven | #374 | `src/lib/services/hub.svelte.test.ts` › falls back to unreachable after repeated failed health probes; `ws.test.ts` › reconnects with capped exponential backoff | `/health` | 0 | Probes and backoff. |
| 19.02 | proven | #374 | `ws.test.ts` › pauses while the page is hidden and reconnects on return | – | 0 | Visibility. |
| 19.03 | proven | #374 | `hub.svelte.test.ts` › routes every pushed event into its own store field | WS; event fixtures | 0 | Six events and the snapshot. |
| 19.04 | open | – | `config-changes.svelte.test.ts` › waits while the form has unsaved changes, then reloads once it is clean | `config_changed` | 0 | Helper exists; four screens use it, the other edit screens do not. |
| 19.05 | proven | #374, #630 | `ws.test.ts` › polls the orchestrator only while a transition runs without a socket; `ActivitiesScreen.test.ts` › follows a start the Hub took while the socket is down | `/api/activity` | 0 | Poll stops when settled. |
| 19.06 | proven | #630 | `HubScreen.test.ts` › keeps what was typed and chosen when the language changes | – | 0 | One screen tested; the rule is shell-wide (the catalog swaps, screens stay mounted). |
| 19.07 | proven | #492, #514, #510, #537, #642, #647 | e2e `users.spec.ts` › opens every route as user only where the role may; `routes.test.ts` › keeps to admins the pages… | fake Hub | 0 | Every part asserted. |
| 19.08 | proven | #507 | `UpdateLayer.test.ts` › reads what the Hub offers once connected, and asks before installing | `/api/update-status` | 0 | Replaces the online check, as the cell says. |
| 19.09 | proven | #485 | e2e `users.spec.ts` › asks for the sign-in again once the session ran out | fake Hub | 0 | 401 brings the sign-in back on the same URL. |

## Cross-cutting sections

### 20. API calls only the legacy UI makes

Of the 94 paths the legacy UI names, every one is called by `app/ui` and reached by a test, or
replaced by a route that `docs/API.md` documents as the same route or its successor:

| Legacy path | New app | Test |
|---|---|---|
| `/api/new-device` (7.1.05) | `POST /api/device-save` (API.md 3.2: `/api/new-device` is an alias) | `DeviceWizardScreen.test.ts` › creates a device from a template… |
| `/api/device-save`, `/api/command-save` (7.4.08, 7.4.09) | same | `AddCommandScreen.test.ts` › saves an HTTP command, then runs it by name |
| `/api/device-net-test`, `/api/device-net-pin-forget` | same | `net-devices.test.ts`; `AddCommandScreen.test.ts` › forgets a pinned key… |
| `/api/bt/reconnect` (7.2.10) | same | `bt-calibration.svelte.test.ts` |
| `/api/remote-scan-stop` (10.02) | same | `BtRemoteScreen.svelte.test.ts` › scans, stops the scan, and pairs… |
| `/api/plugins/pull` (15.02) | same | `PluginsScreen.test.ts` › runs the lifecycle actions… (mutation caught) |
| `/api/update-channel`, `/api/update-dev-builds` (16.15, 16.16) | same | `UpdateSection.test.ts`, `update.test.ts` |
| `/api/bt-key`, `/api/bt-text`, `/api/bt-mouse` | WebSocket `bt_key`, `bt_text`, `bt_mouse` (API.md 10.7) | `BtInput.svelte.test.ts`, `bluetooth.test.ts` |
| `/api/device-commands` | the commands come with `GET /api/inventory` | `DeviceScreen.test.ts` |
| `/api/remote-pair-status` | `GET /api/remote-status` (API.md 6.6: same route) | `bt-remote.test.ts` |
| `/api/update-check-state` | `POST /api/update-check` (API.md 2.2: same route) | `UpdateSection.test.ts` |
| `/api/users/delete` | `DELETE /api/users` (API.md 11: same route) | `AccountsSection.test.ts` |
| `/ir/new-device`, `/ir/device`, `/ir/device-mqtt`, `/ir/device-power`, `/ir/command`, `/ir/delete-device`, `/ir/delete-command`, `/bt/delete-command` | `/api/device-save`, `/api/command-save`, `/api/device-delete`, `/api/command-delete` (`docs/API.md` documents each legacy path as their alias) | `devices.test.ts`, `commands.test.ts`, `BtKeyboardScreen.svelte.test.ts` |
| `/api/icons/archive` | not used: the icon pack cache is row 16.20, open | – |

The `frontend/` client methods the section lists are all reached through these routes.

### 21. Only in `frontend/`

| Function | Status | PR | Test |
|---|---|---|---|
| IR Lab: a list of commands with a delay, abort | proven | #546 | e2e `ir-tools.spec.ts` › the IR lab sends the ticked commands of a device in order; `command-run.svelte.test.ts` › stops at once, in the middle of a gap |
| RF link statistics per slot | weak | #506 | `RemotesScreen.svelte.test.ts` › shows the receiver and one card per slot… asserts frames and acked; retries, NAKs and last seen (`RfSlotCard.svelte:123-140`) only in `rf-status.test.ts` |
| Remote theme picker | proven | #506 | e2e `rf-remotes.spec.ts` › saves the settings of a remote, headless only after two confirmations |
| Where a key's binding comes from, default and nothing, Revert | proven | #540 | `RemoteButtonsScreen.svelte.test.ts` › shows each key with what it does and where that comes from; › keeps unsaved changes through a change on the Hub, and Revert restores the stored map |
| Cancel a starting activity from the transition banner | proven | #509 | `ActivityBanner.svelte.test.ts` › shows a start step by step, the request queued behind it, and cancels it; e2e `remote.spec.ts` |
| Docs link of a plugin in the marketplace | proven | #516 | `PluginsScreen.test.ts` › reads the catalog once opened and offers what each entry allows |
| User role chosen when creating a user | proven | #514 | `AccountsSection.test.ts` › adds an account with the role chosen; e2e `users.spec.ts` |

### 22. Known bugs

None is reproduced, and each has a test:

| Bug | New app | Test |
|---|---|---|
| Power Off card's Turn off throws | the entry calls the activity control | `ActivitiesScreen.test.ts` › turns off the running activity from its own row and from Power Off (mutation caught); e2e `activities.spec.ts` |
| `#curDevBtHost` always `undefined` | the host is linked at once with `/api/bt-link-device`; the save has no host field | `DeviceSettingsScreen.test.ts` › shows the linked host, and links the device to another paired host |
| Hub id backup: `/export/hub-id` 404, `hub_id` import 400 | no Hub id target; it travels in the full bundle | `backup.test.ts` › offers no Hub id target, which the Hub does not have (mutation caught) |
| `frontend/` "Export Remotes" asks for `/export/remotes` | only the nine targets the Hub has | `BackupScreen.test.ts` › downloads each backup under the Hub file name… |

### 23. Dead code

Nothing listed was ported: no Bulk IR lab of `app_lab.js` (the IR Lab comes from `frontend/`),
none of the compatibility elements, none of the handlers for missing ids, no `firmware` target.
Of the client methods with no legacy caller, the new app has `cancelActivity` (used: 2.2.02) and
its own `sendDeviceCommand` (used by every command send), not the legacy one. Every export under
`app/ui/src` has a caller; `routerContext` (`lib/router/context.ts`) is used only by tests.

## `UI_DESIGN.md` sections 1 to 19

Most of the design is met and tested: tokens, type scale, window sizes and rail, tabs and
routes, Settings list, sign-in and first run, base components, keys (fire on lift, slide-off,
hold to repeat at 400 and 180 ms, toggles once), wizard and Save bar, reduced motion, axe in both
themes, eight languages, Phosphor icons, size budgets. Where the app differs (none of these
is in the legacy UI, so none is a parity gap; the favicon the legacy page has came with #705):

| Section | Difference | Where |
|---|---|---|
| 7.3, 9, 18 | No state strip of the activity's devices on the running remote (the device page has one) | `features/remote/RunningRemote.svelte` |
| 7.3 | No Fix it sheet ("Something not right?", per-device fixes, Resend everything); Fix exists only on a failed step | `features/remote/FailureCard.svelte` |
| 10.1 | No hold action after 500 ms, and no dot on such a key | `features/remote/RemoteKey.svelte` |
| 2 | The rail mark is a drawn glyph, not the Harmony-NG icon (the tab and home-screen icons are, since #705) | `features/shell/AppShell.svelte:340` |
| 8 | No command picker sheet (device chips, search, check): plain selects | `activities/editor/StepRow.svelte`, `settings/remotes/BindingEditor.svelte` |
| 10.2 | "Changed elsewhere" handling on four screens only (row 19.04) | `lib/services/config-changes.svelte.ts` |
| 1.7 | Polls although an event exists: Remotes every 5 s, the B25 page every 2 s | `RemotesScreen.svelte:285`, `BtRemoteScreen.svelte:226` |
| 7.4 | Row menu has no Try the buttons or Sequence; the running card has no Buttons or Edit; no "No buttons set up" warning; an extra Refresh | `features/activities/*` |
| 7.1 | Rows, not cards; the empty-state buttons open the tabs, not Add device and New activity | `features/remote/RemoteScreen.svelte` |
| 7.2 | A step is only sent or failed: no confirmed, skipped or waiting (needs the Hub's progress events) | `features/remote/TransitionCard.svelte` |
| 10.3 | The Hub's message is appended to the sentence, not under Details | `lib/i18n/locales/en.ts` |
| 6.2, 8 | The activity banner is a standing strip on every screen but Remote, which the design does not have | `features/shell/ActivityBanner.svelte` |
| 6.1 | Safe areas top and bottom only; no list-and-detail view from 840 px | `lib/design/tokens.css` |
| 11 | No 6 px fade-up on a screen change; `--dur-long` unused | `lib/design/tokens.css` |
| 2, 4 | "Open Remote" and "Power Off" not in sentence case; card title weight 600, not 500 | `en.ts:37,1629,1692`, `CurrentActivityCard.svelte:97` |
| 6.3 | The Bluetooth keyboard tool is under Devices, tools, not Settings, Bluetooth | `lib/router/routes.ts` |
| 13, 19 | Doc out of date: eight languages, not six; the light theme and #314 are settled | `docs/UI_DESIGN.md` |

Not tested anywhere: the token values against 3.1, 48/56/64 px targets beyond one Smart Keyboard
spec, 200 % text on `/devices/:id` (`/remote` is in `a11y-text.spec.ts` since #665), Escape, PageUp/PageDown and media keys on the
keypad, and that no request goes to a host other than the Hub (CSP allows `http:` and `https:`
for other Hubs).

## Navigation depth

Every function is at most three taps from a tab except those below. Each is compared with the
legacy UI's path to the same function, counted the same way from its Settings tab (one tap on a
section card; a native select counts two, open and pick; the tap on the control counts). A
function deeper in the new app than in the legacy UI is a parity gap (P2); one at the same
depth or shallower is a design target of `UI_DESIGN.md` (P3).

| Rows | Function | New app | Taps | Legacy | Taps | Gap |
|---|---|---|---|---|---|---|
| 11.3.10 | Screen preview views | Settings › Remotes › Button map › Show the screen › view | 4 | RF remote card › view bar (`#remoteScreenViewBar`) | 2 to 3 | P2 |
| 11.3.23 | Long and double press of a key of Off (the global page) | Settings › Remotes › Button map › key › Long press | 4 | RF remote card (opens on Off) › key › Long press tab | 3 | P2 |
| 6.11 to 6.13 | Add a delay or Switched step, move or delete a step, test live | Activities › More › Edit › Review › Advanced › control | 5 | Activities Setup card › Edit & Steps › Turn-On tab › control | 4 | P2 |
| 6.10, 6.15 | Edit a step, save | Activities › More › Edit › Review › Advanced | 4 | as above | 3 to 4 | P3 |
| 11.3.23 | Long and double press of an activity's key | as above, activity picked | 4 | RF card › activity select › key › tab | 5 | P3 |
| 11.3.24 | Create or rename a key layer | Settings › Remotes › Button map › Key layer › Create or Rename | 4 to 5 | RF card › Mapping Scope select › + or ✎ | 4 to 6 | P3 |
| 11.3.14, 11.3.17, 11.3.21, 11.3.22 | Activity screen buttons, gestures, favourites | Activities › More › Buttons (3), 4 with several remotes or through Settings | 3 to 4 | RF card › activity select › control | 4 | P3 |
| 7.2.11 | Bluetooth delay auto-detect | Devices › device › Settings › Auto-detect › Start › Apply | 5 | Devices Setup card › device select › Device Settings › Edit Details › Auto-detect › Start › Apply | 6 to 8 | P3 |
| 7.3.02, 7.3.06 | Delete a command, its hold behaviour | Devices › device › Commands › Edit › control | 4 | Devices Setup card › device select › row control | 2 to 4 | P3 |
| 7.4.02 to 7.4.04, 7.4.06, 7.4.11 | Harmony archive, community databases, pasted code, custom code | Devices › device › Commands › Add command › tab | 4 (5 on a combined device) | Devices Setup card › device select › Add / Learn › mode | 3 to 7 | P3 |
| 7.4.12 | SmartIR air conditioner | … › Add command › Community › database › search › file | about 7 | … › Search Database › source › search › result | 7 to 9 | P3 |
| 10.07 | B25 auto-map for a device | Settings › Bluetooth › Bluetooth remote › device › Auto-map | 4 | BT Remote card › device select › Auto-map › Save All | 5 to 7 | P3 |
| 16.16 | Follow a development build | Settings › Hub › Development build › build › Follow this build | 4 | System card › channel select › build select › Choose this build | 6 | P3 |

Where the legacy count depends on a device or activity already being selected, the table gives
both ends. The B25 page (`/settings/remotes/b25`) goes back to Settings, Remotes, but only
Settings, Bluetooth links to it.

## Reference journeys

Lot 00 planned Playwright scenarios on the legacy UI; none were written, and `android-app/` has
no tests. The comparison is made from the legacy code: for each main journey, what the legacy UI
sends to the Hub, and the e2e spec that runs the same journey on the new app against a fake Hub.

| Journey | Legacy (`android-app/src`) | New app spec | Same result |
|---|---|---|---|
| Start an activity, send keys, hold to repeat, sleep timer, Power Off | `/api/activity-start` `{id}`, `/api/ir-send` press/hold/release, `/api/sleep-timer`, `/api/activity-stop` | `remote.spec.ts` › starts an activity from a card…; › sends the running activity keys…; › sets, shows and cancels the sleep timer… | yes; the start body is `{activity}`, the field `docs/API.md` 4.3 names |
| Device page: find and send a command, power | `/api/devices`, `/api/device-commands`, `/api/ir-send` | `devices.spec.ts` › lists the devices and sends a command found by the search; › opens a device, sends its commands and power | yes; commands read from `/api/inventory` |
| Create, edit, test, delete an activity | `/api/activity-save`, `/api/activity-test-sequence`, `/api/activity-delete`, `/api/rf-mapping-save` | `activities.spec.ts` (6 tests) | yes |
| Add a device (IR, template, plugin) | `/ir/new-device`, `/api/new-device` | `device-new.spec.ts` (3 tests) | yes, through `/api/device-save` |
| Add commands (learn, BT key, MQTT, HTTP) | `/api/capture`, `/api/command-save`, `/api/device-mqtt-test`, `/api/device-net-test` | `device-new.spec.ts`, `devices.spec.ts` › adds a Bluetooth key and an MQTT command…; › saves an HTTP device's connection… | yes |
| Device settings, delete with its users | `/ir/device-power`, `/api/device-save`, `/api/device-delete` | `device-settings.spec.ts` (5 tests) | yes; the BT host bug (22) fixed |
| Bluetooth host: pair with PIN, link, forget | `/api/bt-pairing`, `/api/bt-pairing-pin`, `/api/bt-link-device`, `/api/bt-forget-host` | `bluetooth.spec.ts` › pairs a host with a PIN, links a device to it and forgets it | yes |
| B25: pair, map, save | `/api/remote-scan`, `/api/remote-pair`, `/api/remote-mapping-save` | `bluetooth.spec.ts` › pairs the Bluetooth remote, maps its keys and saves the map | yes |
| Keyboard, touchpad, macros | `/api/bt-key`, `/api/bt-text`, `/api/bt-mouse` | `bt-input.spec.ts` (4 tests) | yes, over the WebSocket |
| RF remotes: pair, update, unpair, settings, push; button map | `/api/rf/*`, `/api/rf-mapping-save`, `/api/rf-mapping-copy` | `rf-remotes.spec.ts` (6 tests), `rf-mapping.spec.ts` (5 tests) | yes |
| Network: static address, Wi-Fi switch, country | `/api/ethernet-save`, `/api/wifi-save`, `/api/wifi-test`, `/api/wifi-country` | `network-integrations.spec.ts` (4 tests) | yes |
| MQTT and Home Assistant | `/api/mqtt-save`, `/api/system-action` | `network-integrations.spec.ts` (2 tests) | yes |
| Backup and restore | `/export/*`, `/import` | `plugins-backup.spec.ts` › downloads the full backup and restores it… | yes; no Hub id or remotes target (22) |
| Plugins: lifecycle, marketplace, repositories | `/api/plugins/*` | `plugins-backup.spec.ts` › runs a plugin lifecycle… | yes |
| Sign-in, users, tokens, roles | `/api/auth/*`, `/api/users`, `/api/system-action` | `sign-in.spec.ts`, `users.spec.ts` (9 tests) | yes |
| Hub update | `/api/update-check`, `/api/update-apply`, `/api/update-status` | `hub-system.spec.ts` › installs, blocks the app through the restart… | yes |
| Several Hubs, network search | probe of `:8089` | `hubs.spec.ts` (5 tests) | yes |

Every journey has a spec; no new `parity-*.spec.ts` was needed for coverage.

### With latency

| Answer delay | Result |
|---|---|
| none | 333 passed |
| 100 ms | 332 passed; `remote.spec.ts` › edits the on-screen buttons of the running activity and saves them to the Hub fails every time (5 of 5), and passes every time without the delay |
| 300 ms | 329 passed; the four other failures are the axe banner test in `a11y.spec.ts`, which calls `page.unrouteAll()` while a delayed answer is pending: a fault of the delay wrapper, not of the app |

The failure is a real bug: in the on-screen buttons editor, Done pressed while Save to the Hub is
still running opens "Discard changes? The on-screen buttons are not saved yet", although the
save goes through (`features/remote/LayoutEditor.svelte`, `close()` reads `dirty`, which stays
true until the Hub answers). The same window exists on every page guarded by
`guardUnsavedChanges`: leaving while a save runs asks to discard changes that are being saved.
#702 (open) fixes it in the shared guard: a page tells it when a save runs, and a way out taken
meanwhile waits for the Hub without asking, then goes on, or asks if the changes are still
unsaved; it adds `tests/e2e/parity-save-latency.spec.ts`, which holds the save answer on three
kinds of page.

## Gaps

P1 blocks the switch (task 5.10), P2 should be fixed before it, P3 can wait.

| # | Gap | Rows | Priority | Owner |
|---|---|---|---|---|
| 1 | Open rows covered by open PRs | 7.4.01 (#695), 9.02 (#696), 19.04 (#698) | P1 | avias8 |
| 2 | ~~Test of a Bluetooth script~~: closed by #703 | 7.4.06 | – | – |
| 2a | ~~Bluetooth delay auto-detect never completes on the page~~: closed by #704 | 7.2.11 | – | – |
| 3 | ~~Leaving a page, or Done in the on-screen buttons editor, during a save asks to discard the changes being saved~~: closed by #702 | 3.07 to 3.12, design 10.2 | – | – |
| 4 | The same for the pages #702 leaves, which end a leave asked during their save by themselves: the activity editor, the device wizard, the command editor and the add-command forms; the button map page (in #693). The device wizard also leaves "Discard changes?" open over the new device's page when it was asked during the save (on `main`) | 6.07, 7.1, 7.3, 7.4, 11.3 | P2 | Triskae |
| 5 | ~~Device settings controls never driven by a test~~: closed by #704 | 7.2.03 to 7.2.16, 18.09 | – | – |
| 6 | ~~The Remotes page's own Push only tested for its failures~~: closed by #719 | 11.1.08 | – | – |
| 7 | Button map: copy settings, number-pad switch, layer delete and Toggle Key Layer, the full key lists of the touch remote and the Companion | 11.3.04, 11.3.06, 11.3.08, 11.3.20, 11.3.24 | P2 | after avias8's remotes PRs |
| 8 | ~~B25: Stop activity never picked; Clear map not followed by a save~~: closed by #707 | 10.05, 10.08 | – | – |
| 9 | ~~Restore of a type other than the bundle, or of pasted text, never sent~~: closed by #708 | 14.02 | – | – |
| 10 | ~~MQTT form: Enabled, client id, discovery prefix, HA discovery driven only in the model; one topic of six asserted~~: closed by #709 | 12.01, 12.02 | – | – |
| 10a | ~~Network: status rows, USB adapter switch, Wi-Fi Save and restart, scan signal~~: closed by #710 | 13.01, 13.04, 13.05, 13.06 | – | – |
| 11 | Other weak rows: the remote's activity icon, the device touchpad, LIRC on the screen, TLS `insecure` and auth `none`, the touchpad ripple, the marketplace's supported device, the RF link statistics' retries, NAKs and last seen (section 21) | 3.04, 4.03, 7.4.03, 7.4.08, 9.05, 15.04 | P3 | Triskae |
| 12 | Native and wrapped app rows, and the no-Hub card's Scan Network (the card is the native app's) | 2.3.01 to 2.3.04, 3.01, 16.20 | P3 for serving the new app by default; P1 for retiring the Capacitor app | native shell (lots 32 to 34) |
| 13 | No state strip and no Fix it sheet on the running remote; the legacy UI has neither | design 7.3 | P3, after V4 | design |
| 14 | ~~No favicon or home-screen icon~~: closed by #705 | design 2 | – | – |
| 15 | No hold action after 500 ms; the legacy UI only repeats a held key (3.14) | design 10.1 | P3, after V4 | design |
| 16 | Functions deeper than in the legacy UI: screen preview views, long press of an Off key, adding, moving and testing activity steps | 11.3.10, 11.3.23, 6.11 to 6.13 | P2 | Triskae |
| 16a | Other functions over three taps, no deeper than in the legacy UI | see [Navigation depth](#navigation-depth) | P3, design target | design |
| 17 | Other design differences | see [`UI_DESIGN.md` sections 1 to 19](#ui_designmd-sections-1-to-19) | P3 | decision first, or the doc follows the app |
| 18 | Transition simulator | 6.16 | P3 | phase 3 engine |

## Not covered

This audit ran on fixtures and fake Hubs only. Before the switch, a person or hardware must do:

- **Regression campaign on a real Hub**: a complex activity, combined devices, plugins, RF
  (pairing, OTA, push, button maps), Bluetooth (hosts, PIN, keyboard, B25), MQTT and Home
  Assistant, network changes (static address, Wi-Fi switch and fallback), backup and restore,
  update and revert. Nothing here wrote to a real Hub.
- **Screen reader pass**: VoiceOver and NVDA on the main journeys, TalkBack later with the
  mobile shell. axe and keyboard specs run in CI; a reader was not used.
- **2018 reference Android phone** (or an equivalent hardware profile): load time and use of the
  main journeys. Only latency was simulated, not a slow CPU.
- **Tauri builds**: desktop and mobile shells do not exist yet; rows 2.3.x and 16.20 wait for
  them.
- **Release candidate with outside testers** who did not build the app.
- **Second reviewer**: plan 07 asks for a legacy-side and a new-app-side reviewer. Without a
  second person, this automated pass plus a human pass replace the second reviewer; the human
  pass reads this report row by row against the running legacy UI and the new app.
