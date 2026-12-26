# Harmony-NG web UI

The new Harmony-NG interface (roadmap phase 5, task 5.2). It is plain Svelte 5 + Vite +
TypeScript — not SvelteKit — so it builds to static files the Hub can serve itself.

Shared building blocks live under `src/lib/` — design tokens, i18n, router, Hub services and
reusable components — and the destination screens live under `src/features/`.

## Requirements

- Node.js `^22.22.2 || ^24.15.0 || >=26`, the floor of jsdom, Vitest and ESLint.

## Scripts

Run every command from `app/ui`.

| Command                | What it does                                                         |
| ---------------------- | -------------------------------------------------------------------- |
| `npm run dev`          | Development server with hot reload.                                  |
| `npm run build`        | Production build into `dist/`.                                       |
| `npm run preview`      | Serves `dist/` locally (build first).                                |
| `npm run check`        | Type checks Svelte and TypeScript sources (`svelte-check` + `tsc`).  |
| `npm run i18n:check`   | Checks keys and placeholders against English; lists machine texts.   |
| `npm run lint`         | ESLint, flat config with typescript-eslint and eslint-plugin-svelte. |
| `npm run format`       | Formats the tree with Prettier.                                      |
| `npm run format:check` | Fails when a file is not formatted.                                  |
| `npm test`             | Component tests with Vitest and Testing Library in jsdom.            |
| `npm run test:watch`   | Component tests in watch mode.                                       |
| `npm run test:e2e`     | Playwright smoke test against `vite preview` (build first).          |
| `npm run size`         | Size budgets (first load, whole app) on `dist/` (build first).       |
| `npm run contract:hub` | Read-only contract check against a real Hub (below).                 |

Playwright needs its Chromium once on a development machine:

```sh
npx playwright install chromium
```

To run on an installed Google Chrome instead, as the CI does on the GitHub runner image (no
browser download), set `E2E_BROWSER_CHANNEL=chrome`.

The end-to-end test starts `vite preview` on port 4173 itself, so run `npm run build` before
`npm run test:e2e`.

`tests/e2e/a11y.spec.ts` runs axe-core on the four tabs and their main sub-pages, in Light and
Dark at 360 and 1440 px, against a Hub that answers with the unit test fixtures
(`tests/e2e/support/a11y-hub.ts`). It fails on a critical or serious WCAG 2.2 A or AA violation.

## Contract check against a real Hub

The tests run the screens against fixtures (`src/test/fixtures`). `npm run contract:hub` checks
those contracts against a real Hub: it sends the GETs the app sends, through the app's own
services, then reads the WebSocket snapshot and five seconds of events through the app's socket
client. Each answer is type-checked by the TypeScript compiler against the type the app gives it,
and compared with its fixture: missing, extra and differently typed members. It sends no `POST`,
no command and no WebSocket action other than the client's keep-alive `ping`. Two GETs are left
out (`src/test/contract/routes.ts`): `/api/rf/sync` makes the remotes redraw, and
`/api/custom-icons/proxy-fetch` would need an outside URL to fetch. Two GETs it sends make the Hub
work without changing anything: `/api/wifi-scan` starts a radio scan, and
`/api/plugins/marketplace` downloads the plugin repositories when its 10-minute cache has expired.

```sh
HNG_CONTRACT_HUB=192.168.1.20:8089 npm run contract:hub
```

Set `HNG_CONTRACT_TOKEN` too for a Hub with authentication on. The report gives types and paths,
and quotes a value only where the compiler names one outside an enum; nothing is written to disk.
It fails when the app cannot read an answer, or reads it with the wrong type. Fixture differences
and the reads a Hub refuses (a `4xx` other than `401`) are reported only. `npm test` skips it.

## Browser support

`vite.config.ts` pins `build.target` to Vite 8's `baseline-widely-available` default: Chrome and
Edge 111, Firefox 114, Safari 16.4 and iOS 16.4. That keeps the build usable on the "phone from
2018" of `docs/UI_DESIGN.md` section 16. Moving the target is a decision, not a side effect of a
Vite upgrade.

## Size budget

`npm run size` gzips every file in `dist/` (level 9), prints a table and checks the two budgets
of `docs/UI_DESIGN.md` section 16:

- **first load, 250 KiB**: `index.html`, the scripts, preloads and stylesheets it loads, and the
  largest language (the chunk Vite names after `src/lib/i18n/locales/<code>.ts`), the most a
  browser fetches before the Remote tab works;
- **whole app, 850 KiB**: every file in `dist/`, every translation included, what the Hub's update
  package carries. The Hub keeps the app gzipped on its flash (`/cache/www/app`), so this is the
  room it takes there. Memory is bounded apart: while the Hub serves the app, by `hub_daemon`'s
  static cache (at most 256 KB on a 32 MB Hub, the rest streamed from flash); during an online
  update, `update.sh` holds the package in `/tmp`, where each file takes whole 4 KB pages (about
  1 MB for the 186 files of main), so there the number of files counts more than this sum.

What 8 or more lazy chunks import is built into one chunk, `shared-*.js`, which the page loads
(`codeSplitting` in `vite.config.ts`): fewer files, and less in all than many small ones.

Each firmware release records both sizes and the number of files: its notes compare them with the
release before, and its `app-ui-size.json` holds those of every release since the first one that
recorded them (`npm run size -- --json <file>`, then `scripts/app_size.py`, in `release.yml`):

```sh
gh release download --repo Harmony-NG/harmony-ng --pattern app-ui-size.json --output -
```

The table marks the first-load files. When a change makes the bundle grow, the report says why
before it is merged.

## Offline rule

Nothing is loaded from the internet to draw a screen: no CDN, no web font, no external icon
service. Icons are Phosphor's SVG paths, bundled with the screens that use them
(`src/lib/icons`), and the build writes the bundled packages' licences to `dist/licenses.txt`.
Everything the UI needs ships in the Hub's image. A feature that genuinely needs the
internet (code database search, plugin marketplace) says so and fetches only when used.
`tests/e2e/no-internet.spec.ts` checks it with the internet cut, on the screens the accessibility
audit visits (`tests/e2e/support/screens.ts`); a new online catalogue is allowed there by name.

The `Content-Security-Policy` meta tag in `index.html` restricts code, styles and images to the
same origin, with exceptions for `data:` images and inline styles. Connections allow `http:`,
`https:`, `ws:` and `wss:` so the REST client and WebSocket can reach a configured Hub origin,
including during development and multi-Hub switching. The offline rule above remains an
application requirement; CSP does not restrict connections to local Hubs. Any additional CSP
set by the Tauri shell is enforced together with this meta policy and can only restrict it
further.

## Layout

The planned layout, whose folders appear with the part that brings them:

```text
src/
  lib/
    design/      design tokens and the primitives that consume them
    i18n/        translation catalogue and helpers
    router/      lazy router and routes
    services/    Hub API, real-time state, storage
    components/  reusable presentation components
    util/        small shared helpers
  features/
    remote/      Remote destination
    activities/  Activities destination and editor
    devices/     Devices destination
    settings/    Settings destination
    shell/       app shell: navigation, top bar, not found, dev gallery
  App.svelte
  main.ts
```

`src/lib/<area>/README.md` says what belongs in each shared folder. `main.ts` applies the theme
and loads the language before mounting, or says to reload when no language can be loaded; the
shell starts the Hub connection.

## On the Hub

The Hub serves this app at `/app/`, its default web UI: `/` is redirected there (`302`, which
the browser does not keep) when the Hub has the app, and opens the legacy web UI otherwise. The
legacy web UI stays at `/index.html`; Settings > App > About links to it, and its header links
back to the app. `build/build_webui.py`, `build/deploy_hub.py`, the release and the development builds
build it into `payload/www/app` (gzipped), and the Hub installs it in `/cache/www/app`, whole: a
web UI without it removes the Hub's. `/app`, and an address with a folder below `/app/`, are
redirected to `/app/` because every asset URL is relative (`base: './'`); an address under
`/app/` with no file name opens the app's page. The app calls the API of the Hub it is served
from.

## Continuous integration

`.github/workflows/app-ui.yml` runs only when `app/ui/**`, the workflow itself or a file its tests
compare the app with changes (the recorded contracts in `tests/fixtures/ha/`, firmware sources such
as `payload/source/rf_proto.h`; the list is at the top of the workflow): `npm ci`, format check,
lint, translation check, type check, component tests, build, size budget, then the Playwright smoke
test. A `ui-v*` tag runs the same checks, then publishes the built app as a release:
[`docs/APP_RELEASES.md`](../../docs/APP_RELEASES.md).
