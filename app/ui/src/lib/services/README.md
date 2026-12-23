# services/

Cross-feature services: Hub API clients, real-time state, storage and the shared preference
store. Feature-specific logic stays in `src/features/`.

- `types.ts` — wire types for REST payloads and WebSocket events, taken from `docs/API.md` and
  `docs/openapi.yaml`; the source section is cited on each non-obvious shape.
- `http.ts` — `HubHttpClient`, a JSON `fetch` wrapper with a configurable Hub origin, bearer
  token, timeout, caller cancellation and the normalised `HubError`
  (`network | timeout | http | unauthorized | parse`), with `hubUnreachable()` for a request that
  got no answer; `keepalive` lets a last request outlive the page. Requests use
  `redirect: 'error'` so a bearer token is never forwarded across a redirect; a Hub saved as
  `http://` behind an `http://` → `https://` redirect proxy therefore reports as unreachable until
  configured with its `https://` URL directly.
- `ws.ts` — `HubWsClient`: connection lifecycle, snapshot and sequenced events, reconnects,
  pause/resume on page visibility and the half-open probe on resume or `online`.
- `wsTypes.ts`, `wsUrl.ts` — the socket contract types and the URL/token helpers.
- `wsProtocol.ts` — pure protocol rules: activity state names, event routing, snapshot resync and
  sequence gaps.
- `wsRequests.ts` — `msgId` request bookkeeping with timeout, send failure and socket close.
- `wsPolling.ts` — REST transition polling used only while a transition runs without a socket.
- `hub.svelte.ts` — Svelte 5 runes store with the connection state of `docs/UI_DESIGN.md`
  section 9, the latest snapshot plus each pushed event, and `resyncCount` / `staleFiles` so a
  screen knows to refetch over REST after a reconnect. `deviceStates` holds the device state of
  docs/API.md 13 by device id, from the snapshot and the `device_state` event. `getHub()` creates the app's instance on
  first call.
- `config-changes.svelte.ts` — `followConfigChanges()` for a screen that edits config files
  (docs/UI_INVENTORY.md 19.04): a `config_changed` naming one of them, or one of them in
  `staleFiles` after a reconnect, reloads the form at once when it has no unsaved changes;
  otherwise the reload waits until the form is saved or discarded, and `changedElsewhere` lets
  the screen say so and offer its `reload()` instead of overwriting the input
  (docs/UI_DESIGN.md 10.2, Saves). The screen gives `read` and `show` apart: what was read is
  shown only if the form is still clean then, so an edit made during the read is kept and the
  reload waits again (also when that read fails), and only the last reload started shows its
  answer. A reload that showed the files calls `markFresh()`; one that fails shows its own error
  and leaves them stale, as does a `show` that returns false (another item opened meanwhile).
- `hubs.svelte.ts` — `HubsStore`: the saved Hubs (`hubs.saved`) and the active one
  (`hubs.active`), none meaning the Hub that serves the page; `hubUrl.ts` turns an address as
  typed into the Hub's origin (`normalizeHubUrl()`, a bare host gets port 8089). The web app served by a Hub only talks to that
  Hub, which refuses requests from another site's page (docs/API.md, "Requests from web pages"):
  choosing another Hub is for the wrapped apps and development on `localhost`. In `app-hub.ts`,
  `configureAppHub()` points `appHubHttp` at the active Hub, and `selectAppHub()`,
  `reloadAppHub()` and `removeAppHub()` switch Hubs in the order below; `hubClient()` makes a
  client for another Hub (the scan, the Hub form) so the app's client keeps its Hub and token.
- `hubSettings.ts` — `GET` and `POST /api/settings` (docs/API.md 1.11); a save sends only the
  fields that changed and returns what the Hub stored.
- `update.ts` — the software update requests (docs/API.md 2.1 to 2.5) and what the app makes of
  the Hub's answers: the offer (an update, a repair, a version that needs the release bundle),
  the channel choice and the development builds the picker lists. The app reads no release
  feed of its own: whether an update exists is the Hub's answer. Check and Install send a token
  only when one is typed, and never a source: the Hub uses the one it stores.
- `system.ts` — the Hub's status, system info, storage, the data on a USB stick, the RF and Bluetooth services, logs, the log level, the
  restart and the revert to the stock firmware (docs/API.md 1.1 to 1.10).
- `ir.ts` — the IR capture mode (docs/API.md 5.5); its presses come as `ir_received` in
  `hub.svelte.ts`.
- `bluetooth.ts` — the Hub as a Bluetooth keyboard (docs/API.md 6.1 to 6.5a): `hub_btstack`'s
  status, pairing mode and its PIN, connecting, disconnecting, linking and forgetting hosts, and
  `reconnectBtHost()`, the reconnect a device's delay measure times (docs/API.md 1.9).
- `bt-remote.ts` — the Bluetooth LE remote (docs/API.md 6.6, 6.7): its status, the scan, pairing,
  and the map of its keys, saved as a whole.
- `network.ts` — the network state, the Ethernet and IP settings, the Wi-Fi scan, test, save and
  fallback networks (docs/API.md 1.5, 8.2, 8.3). The Wi-Fi requests wait 30 s: a test or a save
  that applies waits up to 12 s for the network on the Hub.
- `mqtt.ts` — the broker settings and state (docs/API.md 8.1), and the Home Assistant
  rediscovery, a publish to `<base>/sync`, which the Hub subscribes to.
- `plugins.ts` — the plugin list (docs/PLUGINS.md), for the Settings status lines; the Plugins
  page extends it.
- `session.svelte.ts` — `SessionStore`: the signed-in account (`unknown`, `open` when sign-in is
  off, `signed-in`, `signed-out`), one session token per Hub in the app storage (`session.token`
  for the page's Hub, `session.token.<hub id>` for a saved one), `useHub()` after a switch, `signIn()` with its
  failure reasons, `signOut()` (on this device first, then `POST /api/auth/logout`), and the end
  of the session on any 401. `appSession()` in `app-hub.ts` builds the
  app's instance on `appHubHttp`; `main.ts` starts it before the shell mounts.
- `access.ts` — accounts (`/api/users`), the sign-in switch and the administrator account
  (`POST /api/system-action` `auth`) and personal access tokens (`/api/auth/tokens`), docs/API.md 11. `access-check.svelte.ts` keeps the accounts and tokens to check that a switch to sign-in on
  answers with (`to_check`) until an admin deals with them (`appAccessCheck()`).
- `app-token.ts` — the login of a saved Hub: `createAppLogin()` signs in once and keeps an access
  token of the account's role, never the password; `endLogin()` deletes it (or logs a session out)
  on sign-out and when the Hub is removed (`removeAppHub()`). A saved Hub's `SessionStore` signs in
  this way (`SessionHub.tokenIdKey`); the page's Hub keeps a 24 h session.
- `hub-images.ts` — `hubImages`: the images of a Hub that does not serve the page, read through its
  client as `data:` addresses, four at a time, the last ones kept. `HubImage.svelte` shows them while
  they are on screen, and a plain `<img>` on the Hub's own page: use it for any image of the Hub.
- `hub-scan.svelte.ts` — `HubScan`: asks `/health` on port 8089 at every address of the local
  /24 subnets, a few at a time, with progress and cancel; it only lists what it finds.
- `platform.ts` — `servedByHub()`: false in a wrapped (Tauri) app, which shows the connect screen
  until a Hub is chosen. `canChooseHub()` in `hubs.svelte.ts` says whether another Hub than the
  page's can be reached at all.
- `commands.ts` — editing a device's commands (docs/API.md 3.5, 3.7): `saveCommand()` (a new
  command, or a saved one changed or renamed, picked by its slot) and `deleteCommand()`, both
  refusing the Hub's `200 {"ok": false}`; `saveMacro()` for its sequences (`transport: "macro"`),
  with `macroTargets()`, the commands a sequence may hold.
- `devices.ts` — the devices API (docs/API.md 3.1, 5.1): `getInventory()`, `sendDeviceCommand()`
  (`POST /api/ir-send`, a person's press with `live` by default, naming a combined device
  command's transport and plugin, and the `press`, `hold` and `release` of a held key;
  `live: false` for a program's list, named by its id), `sendIrCode()` (a code no command holds
  yet, on a port and with the press repeats given) and
  `deviceTransports()`, how the Hub reaches a device (IR, Bluetooth, network, MQTT, plugin,
  Home Assistant) from its `type`; `POWER_NAMES`, the command names the Hub treats as power
  commands; `commandSlot()`, the id, transport and plugin that pick one command;
  `commandIndex()`, the command a binding names among a device's; `createDevice()`
  (`POST /api/device-save` without an id, 3.2) and `mqttButtonTopic()`; `saveDevice()` (3.2: the
  settings that changed, a field left out keeps its value), `deleteDevice()` and
  `deviceUsersOf()`, what still uses a device the Hub refused to delete (3.3).
- `device-templates.ts` — the device templates of harmony-ng-plugins (`devices/`), downloaded by
  the browser from jsDelivr, else raw.githubusercontent, once the user opens the list
  (`appTemplates()`), and the device a template becomes (`buildDeviceFromTemplate()`), as the
  legacy `android-app/src/device_templates.js`.
- `ha-bridge.ts` — `getHaBridge()` and `forgetHaBridge()`: the Home Assistant bridge status and
  forgetting its stored instance (docs/API.md 12.6).
- `inventory.svelte.ts` — `InventoryStore`: the active Hub's devices, read once for every screen
  and again when `config_changed` names `devices` or `devices` is in `staleFiles`; a reply from
  the Hub used before a switch is dropped. `appInventory()` in `app-hub.ts` is the app's instance;
  a screen calls `follow()` while it initialises.
- `remote-layouts.ts` — `getRemoteLayouts()` (`GET /api/ui-remote-layout`, docs/API.md 7): the
  remote layouts by `layoutKey('activity', id)` for the legacy web and Android remotes and by
  `webLayoutKey()` of it for the web remote, and `changeRemoteLayouts()`, which saves some of them.
- `stored-layouts.svelte.ts` — `followStoredLayouts()`: those layouts as an editor of some of them
  holds them. It reads the file again when `config_changed` names `remote_layouts`, tells a change
  to a layout being `edited` from the editor's own save and from the other layouts, shows the
  others at once, and turns `changedElsewhere` true for that one. Its `save()` sends nothing over
  a layout saved elsewhere until told to `replace` it, also on a Hub that does not name the file.
- `plugins.ts` — the plugin list (docs/PLUGINS.md), for the Settings status lines; the Plugins
  page extends it.
- `session.svelte.ts` — `SessionStore`: the signed-in account (`unknown`, `open` when sign-in is
  off, `signed-in`, `signed-out`), one session token per Hub in the app storage (`session.token`
  for the page's Hub, `session.token.<hub id>` for a saved one), `useHub()` after a switch, `signIn()` with its
  failure reasons, `signOut()` (on this device first, then `POST /api/auth/logout`), and the end
  of the session on any 401. `appSession()` in `app-hub.ts` builds the
  app's instance on `appHubHttp`; `main.ts` starts it before the shell mounts.
- `access.ts` — accounts (`/api/users`), the sign-in switch and the administrator account
  (`POST /api/system-action` `auth`) and personal access tokens (`/api/auth/tokens`), docs/API.md 11. `access-check.svelte.ts` keeps the accounts and tokens to check that a switch to sign-in on
  answers with (`to_check`) until an admin deals with them (`appAccessCheck()`).
- `app-token.ts` — the login of a saved Hub: `createAppLogin()` signs in once and keeps an access
  token of the account's role, never the password; `endLogin()` deletes it (or logs a session out)
  on sign-out and when the Hub is removed (`removeAppHub()`). A saved Hub's `SessionStore` signs in
  this way (`SessionHub.tokenIdKey`); the page's Hub keeps a 24 h session.
- `hub-images.ts` — `hubImages`: the images of a Hub that does not serve the page, read through its
  client as `data:` addresses, four at a time, the last ones kept. `HubImage.svelte` shows them while
  they are on screen, and a plain `<img>` on the Hub's own page: use it for any image of the Hub.
- `hub-scan.svelte.ts` — `HubScan`: asks `/health` on port 8089 at every address of the local
  /24 subnets, a few at a time, with progress and cancel; it only lists what it finds.
- `platform.ts` — `servedByHub()`: false in a wrapped (Tauri) app, which shows the connect screen
  until a Hub is chosen. `canChooseHub()` in `hubs.svelte.ts` says whether another Hub than the
  page's can be reached at all.
- `commands.ts` — editing a device's commands (docs/API.md 3.5, 3.7): `saveCommand()` (a new
  command, or a saved one changed or renamed, picked by its slot) and `deleteCommand()`, both
  refusing the Hub's `200 {"ok": false}`; `saveMacro()` for its sequences (`transport: "macro"`),
  with `macroTargets()`, the commands a sequence may hold.
- `devices.ts` — the devices API (docs/API.md 3.1, 5.1): `getInventory()`, `sendDeviceCommand()`
  (`POST /api/ir-send`, a person's press with `live` by default, naming a combined device
  command's transport and plugin, and the `press`, `hold` and `release` of a held key;
  `live: false` for a program's list, named by its id), `sendIrCode()` (a code no command holds
  yet, on a port and with the press repeats given) and
  `deviceTransports()`, how the Hub reaches a device (IR, Bluetooth, network, MQTT, plugin,
  Home Assistant) from its `type`; `POWER_NAMES`, the command names the Hub treats as power
  commands; `commandSlot()`, the id, transport and plugin that pick one command;
  `commandIndex()`, the command a binding names among a device's; `createDevice()`
  (`POST /api/device-save` without an id, 3.2) and `mqttButtonTopic()`; `saveDevice()` (3.2: the
  settings that changed, a field left out keeps its value), `deleteDevice()` and
  `deviceUsersOf()`, what still uses a device the Hub refused to delete (3.3).
- `device-templates.ts` — the device templates of harmony-ng-plugins (`devices/`), downloaded by
  the browser from jsDelivr, else raw.githubusercontent, once the user opens the list
  (`appTemplates()`), and the device a template becomes (`buildDeviceFromTemplate()`), as the
  legacy `android-app/src/device_templates.js`.
- `ha-bridge.ts` — `getHaBridge()` and `forgetHaBridge()`: the Home Assistant bridge status and
  forgetting its stored instance (docs/API.md 12.6).
- `inventory.svelte.ts` — `InventoryStore`: the active Hub's devices, read once for every screen
  and again when `config_changed` names `devices` or `devices` is in `staleFiles`; a reply from
  the Hub used before a switch is dropped. `appInventory()` in `app-hub.ts` is the app's instance;
  a screen calls `follow()` while it initialises.
- `remote-layouts.ts` — `getRemoteLayouts()` (`GET /api/ui-remote-layout`, docs/API.md 7): the
  remote layouts by `layoutKey('activity', id)` for the legacy web and Android remotes and by
  `webLayoutKey()` of it for the web remote, and `changeRemoteLayouts()`, which saves some of them.
- `plugins.ts` — the plugin routes (docs/PLUGINS.md): installed plugins and their lifecycle,
  the marketplace (read only when asked: the Hub fetches it from the internet), repositories,
  installs with the browser download fallback, pairing, and the rules the screens show
  (`marketplaceOffer()`, `pluginState()`); `pluginDefaultCommands()`, the commands a new device
  of the plugin starts with.
- `backup.ts` — `GET /export/<target>` and `POST /import` (docs/API.md 9): the backup types the
  Hub has (the Hub id only inside the full bundle), `checkBackup()` with the Hub's own checks
  before anything is sent, and `compareRestored()` to compare what the Hub stored with the file.
- `rf.ts` — the Harmony RF remotes (docs/API.md 7): status, pairing, wake and sleep, settings
  push and pull, a remote's stored settings and the RF firmware update. The status itself also
  comes pushed as `rf_status` in `hub.svelte.ts`.
- `rf-status.ts` — what the RF status says, as pure functions: the six slots, battery, the RF
  update's phase and the locks it puts on the other actions, the update offer, a pending push.
- `button-maps.ts` — the button map of an RF remote's slot (docs/API.md 6.7, 7.6):
  `getButtonMap()`, `saveButtonMap()` and `copySlot()`, which copies another slot's mappings or
  settings on the Hub. The B25 Bluetooth remote's map is in `bt-remote.ts`.
- `remote-renderer.ts` — `loadRemoteRenderer()`: the remote's own screen code compiled to
  WebAssembly (`tools/remote_render`), which the Hub serves for its web UI in the web root's
  `assets/`; imported the first time a page asks for it, once per Hub. The app's CSP allows
  `'wasm-unsafe-eval'` for it.
- `activities.ts` — the activities API (docs/API.md 4): the list, start, power off, cancel,
  Help's re-send and the sleep timer, and the editor's save (no id creates one, and the answer
  has none, so the caller reads the list again) and delete (a `200 {ok:false}` is a `HubError`).
- `activity-control.svelte.ts` — `ActivityControl`: the activity list, the running activity and
  the transition under way (target, steps, failed steps, the queued "Next" request), followed from
  the Hub store, and the actions that start, power off, cancel or set the sleep timer. The shell
  creates one and hands it down by context (`getActivityControl()`), so a start from any screen
  shows in the activity banner over every view. A refused request lands in `error` until the
  activity banner reports it.
- `platform.ts` — `servedByHub()`: false in the wrapped apps, which have no Hub until one is added.
  `nativeShell()`: what a wrapped app provides as `window.__HARMONY_NG_SHELL__`, set before this app
  starts. Its `allowHub(url)` is called with the address typed in the Hub form before the first
  request there, for an app that reaches only the Hubs the user chose. The subnet scan is then
  left out: `HubScan` lists the Hubs of its `findHubs(signal)` instead, if it has one, and
  `canSearchHubs()` says whether there is a search at all. Null in a browser, where nothing
  changes.
- `storage.ts` — small key-value interface, the `localStorage` implementation under the
  `harmony-ng.` prefix (`appStorage()`), and a Tauri implementation later.

Fixtures shared by contract tests live in `src/test/fixtures/`. They use placeholder names,
ids and addresses only. `src/test/mock-hub-http.ts` gives a test a Hub client whose `get` and
`post` are mocks, typed as the app's client.

Connection recovery reads `http.token` on every socket attempt. After two upgrades fail before
opening while `/health` answers, the store checks `/api/auth/me`; a 401 reaches the HTTP auth
hook and leaves the store `unauthorized` without retries. `HubHttpClient.setToken()` notifies the
store on every token change, including logout and account switches, and replaces the old socket.
Custom HTTP adapters can implement `onTokenChange`, or call `store.retry()` after changing their token. Dispose removes the subscription.

An open socket sends a ping after 30 seconds without incoming frames, and also after a request
timeout. A failed probe reconnects. An upgrade that neither opens nor fails is closed after
10 seconds so the health and reconnect loop continues. Retry also probes health. A sequence gap
requests a fresh authoritative snapshot.
This app caps frames at 4095 UTF-8 bytes, even though authenticated admin connections on the Hub
can accept up to 65535 bytes; large IR payloads use `POST /api/ir-raw`.

`baseUrl` selects a Hub; it does not bypass the Hub's origin policy (`http_util.c`). Browser
transports work from the Hub's own origin, local development origins and the allowed Capacitor
origins. Arbitrary hosted pages and Tauri webview origins are not currently allowed. The Tauri
shell is not implemented by this service PR: it must supply native HTTP and WebSocket adapters
through `fetch` and `socketFactory`, or land a separately reviewed Hub origin-policy change.
The CSP alone does not enable cross-origin access. No native adapter is included here.

The build size reported by this standalone PR excludes services not yet imported by a screen.
Measure again when the shell integrates them.

Configure the singleton before mounting the app shell, retaining the HTTP client for login,
logout, the unauthorized hook and Hub selection. In the web app, `main.ts` does it with
`configureAppHub()` from `app-hub.ts`, whose `appHubHttp` is that retained client. The general
form:

```ts
const http = new HubHttpClient({ baseUrl, fetch: nativeFetch, onUnauthorized });
getHub({ http, socketFactory: nativeSocketFactory });
// The shell and screens now use getHub() without options.
// Login/logout update http.setToken(token) / http.setToken(null).
```

The native adapters in this example are supplied by the future Tauri integration. Supplying
options after the singleton exists throws instead of silently ignoring them; dispose it first
when replacing adapters. The first of `start()` or `retry()` adopts the currently selected Hub
without marking config files stale; a later base URL change is a switch. Calling `start()` again
on an open socket keeps it as it is. For a store that already had `start()` or `retry()` and uses
`HubHttpClient`, shells that manage both the Hub URL and token together can switch Hubs atomically
with `selectHub()` (including when the new token is `null` or unchanged):

```ts
http.selectHub(nextHub.baseUrl, nextHub.token ?? null);
```

In the web app, `selectAppHub()` and `reloadAppHub()` in `app-hub.ts` still update the base URL
first and let `appSession().useHub()` apply that Hub's own token (`setBaseUrl()` clears the
previous Hub's bearer token so it can never be sent to the new Hub, and `reloadAppHub()` calls
`retry()` when the token stays `null`).

Do not retry between `setBaseUrl()` and `setToken()`: `setBaseUrl()` clears the old bearer token
to prevent cross-Hub token leaks, and `selectHub()` handles both the token update and notifying
`onTokenChange` listeners when switching to an open Hub (`null`). Any custom `webSocketUrl`
getter must already point to the selected Hub before calling `selectHub()` or `setToken()`. Custom
HTTP adapters without `onTokenChange` must always call `retry()` after updating both the base URL
and token.
The store detects a changed base URL, replaces its WebSocket client, clears all per-Hub state
and marks every config file stale. Sequence history and activity-transition polling start fresh;
the store ignores late responses to its own requests from the previous Hub. Retrying the same
Hub preserves its last state.

Screens must separately discard results of their own HTTP requests started before a Hub switch.
Those promises still resolve or reject for their original caller; only a stale 401's auth hook is
suppressed by the HTTP client. Use a screen-level Hub-selection generation or cancel requests on
switch, and check that a response still belongs to the active selection before applying it.

Native HTTP requests and WebSocket upgrades must omit `Origin`: forwarding the Tauri webview
origin is still rejected by the Hub. Validate this on the wire when integrating the adapters;
a transport being native alone does not guarantee that it omits that header.

Hubs with [firmware PR #414](https://github.com/Harmony-NG/harmony-ng/pull/414) close sockets whose
session or token ended themselves. This app still closes its own socket on logout and account
switches, so older Hubs behave the same; no firmware changes are included here.
