# Harmony-NG web UI

The new Harmony-NG interface (roadmap phase 5, task 5.2). It is plain Svelte 5 + Vite +
TypeScript — not SvelteKit — so it builds to static files the Hub can serve itself.

This first lot is the skeleton only: the app name, the domain layout, the tooling and the
size budget. Design tokens, base components, i18n, the router and the services land on top of
it in later lots.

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
    services/    Hub API, real-time state, auth, storage
    components/  reusable presentation components
  features/
    remote/      Remote destination
    activities/  Activities destination and editor
    devices/     Devices destination
    settings/    Settings destination
  App.svelte
  main.ts
```

`src/lib/<area>/README.md` says what belongs in each shared folder; each feature folder is
empty until its lot.

## Continuous integration

`.github/workflows/app-ui.yml` runs only when `app/ui/**` or the workflow itself changes:
`npm ci`, format check, lint, type check, component tests, build, size budget, then the
Playwright smoke test.
