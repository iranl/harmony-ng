# services/

Cross-feature services: Hub API clients, real-time state, storage and the shared preference
store. Feature-specific logic stays in `src/features/`.

- `types.ts` — wire types for REST payloads and WebSocket events, taken from `docs/API.md` and
  `docs/openapi.yaml`; the source section is cited on each non-obvious shape.
- `http.ts` — `HubHttpClient`, a JSON `fetch` wrapper with a configurable Hub origin, bearer
  token, timeout, caller cancellation and the normalised `HubError`
  (`network | timeout | http | unauthorized | parse`).
- `ws.ts` — `HubWsClient`: connection lifecycle, snapshot and sequenced events, reconnects,
  pause/resume on page visibility and the half-open probe on resume or `online`.
- `wsTypes.ts`, `wsUrl.ts` — the socket contract types and the URL/token helpers.
- `wsProtocol.ts` — pure protocol rules: activity state names, event routing, snapshot resync and
  sequence gaps.
- `wsRequests.ts` — `msgId` request bookkeeping with timeout, send failure and socket close.
- `wsPolling.ts` — REST transition polling used only while a transition runs without a socket.
- `hub.svelte.ts` — Svelte 5 runes store with the connection state of `docs/UI_DESIGN.md`
  section 9, the latest snapshot plus each pushed event, and `resyncCount` / `staleFiles` so a
  screen knows to refetch over REST after a reconnect. `getHub()` creates the app's instance on
  first call.
- `storage.ts` — small key-value interface, the `localStorage` implementation under the
  `harmony-ng.` prefix (`appStorage()`), and a Tauri implementation later.

Fixtures shared by contract tests live in `src/test/fixtures/`. They use placeholder names,
ids and addresses only.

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
logout, the unauthorized hook and Hub selection:

```ts
const http = new HubHttpClient({ baseUrl, fetch: nativeFetch, onUnauthorized });
getHub({ http, socketFactory: nativeSocketFactory });
// The shell and screens now use getHub() without options.
// Login/logout update http.setToken(token) / http.setToken(null).
```

The native adapters in this example are supplied by the future Tauri integration. Supplying
options after the singleton exists throws instead of silently ignoring them; dispose it first
when replacing adapters. For a changed `http.baseUrl`, call `getHub().retry()` to reconnect,
including from `unauthorized`: rejected credentials are remembered for that Hub only.
Use the selected Hub's token (or `null`) when switching; session tokens belong to their Hub.
Native HTTP requests and WebSocket upgrades must omit `Origin`: forwarding the Tauri webview
origin is still rejected by the Hub. Validate this on the wire when integrating the adapters;
a transport being native alone does not guarantee that it omits that header.

Firmware follow-up (outside this PR): the Hub authenticates a WebSocket at upgrade and currently
keeps that role after the session is logged out. Closing this app's socket on a token change
prevents it from reusing the old session, but cannot revoke other already-open sockets. The Hub
needs to close sockets associated with ended sessions and cover that behavior with an integration
test. Revoked tokens and deleted accounts need their own verification too; the review measured
session logout only. See the [follow-up review comment](https://github.com/iranl/harmony-ng/pull/374#issuecomment-7465428940).
