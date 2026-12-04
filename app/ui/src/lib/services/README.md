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
