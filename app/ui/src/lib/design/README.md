# design/

Design tokens (colours, typography, spacing, radii, elevation, motion) and the primitives
that consume them. Tokens are defined once here and every screen reads them; no colour, radius
or type size is written outside this folder.

`theme.svelte.ts` owns the colour scheme. `initTheme()` creates the app's store on first call,
applies `data-theme` to `<html>` and follows the system preference until the user picks one;
the choice is kept in the app storage (`harmony-ng.theme`). The app shell calls it once at
start-up. Before that, `public/theme-boot.js`, a classic script in `<head>`, sets a saved Dark,
Light, Signature or Signature Glass so the first paint does not flash the other theme. `createThemeStore(environment)` exists for tests and supplies its own root, storage and
media query.

`app-theme.ts` adds the Hub's app theme plugins (docs/PLUGINS.md, App themes): the app shell
reads `GET /api/plugins/app-themes` on every connection and hands the list to the store
(`setAppThemes`). A plugin theme is the preference `plugin:<id>`: its base theme as `data-theme`
and its tokens as inline custom properties on `<html>`, only those in `APP_THEME_TOKENS` and only
values the Hub accepts. The store keeps a copy (`harmony-ng.theme-plugin`) for `theme-boot.js`,
which checks it again before the first paint.
