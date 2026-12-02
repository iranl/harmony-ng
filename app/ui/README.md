# Harmony-NG web UI

The new Harmony-NG interface (roadmap phase 5, task 5.2). It is plain Svelte 5 + Vite +
TypeScript — not SvelteKit — so it builds to static files the Hub can serve itself.

What is here: the design tokens and shared components, the six-language i18n, the hash router
with the four tabs and the responsive shell, and the Hub services (REST, WebSocket, live state).
The tab screens are placeholders until their lots.

## Requirements

- Node.js 22.12 or newer.

## Scripts

Run every command from `app/ui`.

| Command                | What it does                                                         |
| ---------------------- | -------------------------------------------------------------------- |
| `npm run dev`          | Development server with hot reload.                                  |
| `npm run build`        | Production build into `dist/`.                                       |
| `npm run preview`      | Serves `dist/` locally (build first).                                |
| `npm run check`        | Type checks Svelte and TypeScript sources (`svelte-check` + `tsc`).  |
| `npm run i18n:check`   | Checks the six catalogues against English (keys, placeholders).      |
| `npm run lint`         | ESLint, flat config with typescript-eslint and eslint-plugin-svelte. |
| `npm run format`       | Formats the tree with Prettier.                                      |
| `npm run format:check` | Fails when a file is not formatted.                                  |
| `npm test`             | Component tests with Vitest and Testing Library in jsdom.            |
| `npm run test:watch`   | Component tests in watch mode.                                       |
| `npm run test:e2e`     | Playwright smoke test against `vite preview` (build first).          |
| `npm run size`         | Size budget check on `dist/` (build first).                          |

Playwright needs its Chromium once on a development machine:

```sh
npx playwright install chromium
```

The end-to-end test starts `vite preview` on port 4173 itself, so run `npm run build` before
`npm run test:e2e`.

## Size budget

`npm run size` gzips every file in `dist/` (level 9), prints a table and fails when the total
goes over **250 KiB** (256 000 bytes), the budget of `docs/UI_DESIGN.md` section 16. When a
change makes the bundle grow, the report says why before it is merged.

## Offline rule

Nothing is loaded from the internet to draw a screen: no CDN, no web font, no external icon
service. Everything the UI needs ships in the Hub's image. A feature that genuinely needs the
internet (code database search, plugin marketplace) says so and fetches only when used.

## Layout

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
and loads the language before mounting; the shell starts the Hub connection.

## Continuous integration

`.github/workflows/app-ui.yml` runs only when `app/ui/**` or the workflow itself changes:
`npm ci`, format check, lint, translation check, type check, component tests, build, size
budget, then the Playwright smoke test.
