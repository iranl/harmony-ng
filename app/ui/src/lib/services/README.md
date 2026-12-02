# services/

Cross-feature services: Hub API clients, real-time state and storage. Feature-specific logic
stays in `src/features/`.

- `types.ts` — wire types for REST payloads and WebSocket events, taken from `docs/API.md` and
  `docs/openapi.yaml`; the source section is cited on each non-obvious shape.
- `http.ts` — `HubHttpClient`, a JSON `fetch` wrapper with a configurable Hub origin, bearer
  token, timeout, caller cancellation and the normalised `HubError`
  (`network | timeout | http | unauthorized | parse`).
- `storage.ts` — small key-value interface, the `localStorage` implementation under the
  `harmony-ng.` prefix (`appStorage()`), and a Tauri implementation later.
