# i18n/

The nine-language catalogue, the translation helper, the missing-key checker and the
pseudo-localisation used by tests. English is the reference language.

## Files

| File                           | Role                                                                                                                                                         |
| ------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `locales/en.ts`                | Reference catalogue; its shape is the `Catalog` type. Always bundled.                                                                                        |
| `locales/<code>.ts`            | `de`, `es`, `fr`, `it`, `nl`, `nb` (Bokmål), `nn` (Nynorsk), `he` (Hebrew); typed as `Catalog`, so a missing or extra key is a type error. Loaded on demand. |
| `catalog-pack.ts`              | Ships the translations without their keys: the build packs each one's messages along English's keys, its chunk rebuilds the catalogue.                       |
| `index.svelte.ts`              | Public entry point and reactive `$state`: lookup, interpolation, plurals, fallback, formatters.                                                              |
| `pseudo.ts`                    | Test-only pseudo-localisation generated from English. Not imported by the app.                                                                               |
| `machine-translated.json`      | Keys translated by machine and not yet checked by a person.                                                                                                  |
| `../../scripts/i18n-check.mjs` | Checks every catalogue against English.                                                                                                                      |

## Using it

```ts
import { getLocale, setLocale, t } from '../lib/i18n/index.svelte';

const label = t('actions.save'); // "Save"
const count = t('counts.activities', { count: 2 }); // "2 activities"
```

The public API:

- `getLocale(): Locale`: the current language; reactive when read in a component.
- `setLocale(code: Locale): Promise<void>`: loads the catalogue, shows it, persists the choice
  in the app storage (`harmony-ng.locale`) and sets `<html lang dir>`. Overlapping calls are safe:
  only the last request is applied, even when it fails. A catalogue that fails to load keeps the
  current language and the stored choice unchanged, and rejects.
- `initLocale(): Promise<Locale>`: saved choice, else browser language (`fr-CA` → `fr`, `no` → `nb`), else
  English. The browser language is not persisted until the user picks one. It rejects when that
  language's catalogue cannot be loaded (the UI then stays in English); catch it at start-up.
  When no request made after it is applied (each failed, or loaded and was replaced by a newer
  one), its language is still shown (not stored), so failed `setLocale()` calls during start-up
  do not leave the UI in English. From then on, while no language is saved, a change of the
  browser language (`languagechange`) is followed, unless a language picked is still loading.
- `followBrowserLocale(): Promise<void>`: forgets the saved choice and shows the browser
  language, else English, as at a first start. Same rules as `setLocale()`: the last request
  wins, and a catalogue that fails to load keeps the current language and the saved choice.
- `isFollowingBrowser(): boolean`: true while no language is saved; reactive. Settings shows
  "System" then.
- `detectBrowserLocale(): Locale`: the first browser language the app has, else English.
- `t(key, params?)`: translation with `{name}` interpolation. A numeric `count` is written in the
  language's format (1234 is `1.234` in German); every other value is inserted as given, so pass
  a quantity through `formatNumber()` first, and ports, years, ids or codes as they are. Plural
  forms follow the rules of the language the text is written in, so an English fallback uses the
  English rules. In development a key missing from the selected catalogue falls back to English
  with a `console.warn`; an unknown key returns itself and warns. In production the English
  fallback still applies, without the warning. A built translation keeps this per-key fallback:
  the build warns about each missing key and ships the rest (see Lazy loading).
- `formatNumber(value, options?)`, `formatDate(value, options?)`,
  `formatRelativeTime(value, unit, options?)`, `formatRegion(code)`: `Intl` formatting in the
  current language.
- `intlLocales(code?)`: the languages to give `Intl`, best first. Nynorsk is `['nn', 'nb']`:
  Chromium has no number, date or name data for it and would use the browser's language.
- `LOCALES`, `DEFAULT_LOCALE`, `isLocale(value)` for a language selector.

`LOCALES` gives each language's own name (`Deutsch`, `Español`, …); those names are proper names
and are never translated.

## Catalogue syntax

Keys are lower case with underscores, grouped in flat objects, and looked up with a dotted path:
`terms.turn_off`, `actions.show_password`, `nav.settings`. A key names what the text is; one key
per sentence, with values as `{name}` placeholders, never glued translated fragments.

A message is either a string or a plural object:

```ts
counts: {
  activities: {
    one: '{count} activity',
    other: '{count} activities',
  },
},
```

Plural forms are `Intl.PluralRules` categories (`zero`, `one`, `two`, `few`, `many`, `other`).
`other` is required; the language provides the categories it uses. `t()` selects the form from
`params.count`, then interpolates the placeholders. Without a numeric `count` it uses `other`
and warns in development. A category the language does not define falls back to `other`.

A translation must keep every `{placeholder}` of the English text, with the same spelling and
the same number of occurrences, and add none. The checker enforces this.

`terms.*` is the glossary: `nav.*`, `counts.*` and every other key that names the same thing must
reuse its word, with the language's normal plural or inflection, so each term is translated once
and the wording stays the same across the app.

## Lazy loading

English is imported statically because it is the fallback. The eight other catalogues are
`import()`ed by `index.svelte.ts`; Vite emits one chunk per language and only the selected one is
fetched: `de-*.js`, `es-*.js`, `fr-*.js`, `it-*.js`, `nl-*.js`, `nb-*.js` and `nn-*.js`.

These chunks carry no keys. The build (`scripts/pack-catalogs.ts`, with `catalog-pack.ts`) packs
each translation as one slot per English message, in English's key order, and the chunk rebuilds
the catalogue along English's keys when it loads. English is therefore in its own chunk,
`en-*.js`, which the page preloads and every translation chunk imports. A key the translation
lacks is an empty slot, left out of the rebuilt catalogue so that `t()` shows it in English, and
the build warns with its name. A key English does not have, or a message where English has a
group, stops the build with its name: a rename cannot move messages under other keys.

## Pseudo-localisation (tests only)

`pseudo.ts` generates a pseudo language from English: ASCII letters get accents, the text is
padded to 30% more than its English length and wrapped in brackets, and `{placeholders}` are
kept; short labels are padded up to three times their length, since they grow the most in
translation. `pseudoCatalog` applies it to the whole catalogue. Render screens with it in Vitest
to catch hard-coded text: it shows without the brackets. Vitest runs in jsdom, which has no
layout, so it cannot show labels that clip; the e2e tests (from the app shell part, #378) check
that with the longest real languages instead:

```ts
import { useCatalogForTests } from '../lib/i18n/index.svelte'; // path from your test
import { pseudoCatalog } from '../lib/i18n/pseudo';

useCatalogForTests(pseudoCatalog); // t() now returns the pseudo texts
// ... render and assert ...
useCatalogForTests(null); // back to the selected language
```

`useCatalogForTests()` throws outside Vitest, and the module is imported only by tests, so neither
is in the production bundle. `pseudo` is not a selectable locale.

## Checking

```sh
node scripts/i18n-check.mjs      # from app/ui
npm run i18n:check               # same, used by CI
```

The checker fails when a catalogue misses a key, has a key English does not have, has a different
placeholder set, misses a plural form, or when `machine-translated.json` names a key that does not
exist. It prints how many machine translations each language still has.

## Adding a key or a language

1. Add the text to `locales/en.ts` first. Other catalogues then fail to type-check until they
   have it too. Until then, `npm run build` and `npm run dev` warn about it and show it in English.
2. Translate it in the eight other catalogues; keep the placeholders and plural categories.
3. If you translated it without a fluent speaker checking it, add the key to the language's list
   in `machine-translated.json`, then run the checker.
4. For a new language: add the code to `Locale`, `LOCALES` and the loaders in `index.svelte.ts`, create
   `locales/<code>.ts` typed as `Catalog`, and add the code to `LOCALES` in
   `scripts/i18n-check.mjs`.

Reuse the legacy wording (`android-app/src/i18n/*.js`) when the same term exists, so the wording
stays consistent between the two interfaces. The shared term list is Activity, Device, Command,
Input, Remote, Hub, Turn off and Fix it.

Hebrew uses RTL document direction; switching to another language restores LTR.
Physical remote layouts, code blocks and technical fields keep LTR. Text fields and their
placeholders follow the selected UI direction. Hebrew machine translations are listed in
`machine-translated.json` and need human review.
