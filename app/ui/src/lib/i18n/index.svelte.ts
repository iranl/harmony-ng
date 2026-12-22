/**
 * Translation helper for the new web UI.
 *
 * English is bundled so there is always a fallback. The eight other catalogues are separate
 * dynamic imports: only the selected language is fetched, and Vite emits one chunk per language.
 *
 * This is a rune module (`.svelte.ts`): `locale` is `$state` and `catalog` is `$state.raw`, so
 * `t()`, `getLocale()` and the formatters stay reactive when read from a component.
 */
import { appStorage } from '../services/storage';
import { isRecord } from '../util/guards';
import { isPluralMessage } from './catalog-pack';
import en, { type Catalog, type Message, type MessageKey, type PluralMessage } from './locales/en';

export type { Catalog, Message, MessageKey, PluralMessage } from './locales/en';

export type Locale = 'en' | 'de' | 'es' | 'fr' | 'it' | 'nl' | 'nb' | 'nn' | 'he';

export interface LocaleInfo {
  /** Language code used in the catalogue filename and in `<html lang dir>`. */
  readonly code: Locale;
  /** The language's own name, never translated. */
  readonly name: string;
}

export const DEFAULT_LOCALE: Locale = 'en';

/** Language selector order; names stay as they are (they are proper names, not UI text). */
export const LOCALES: readonly LocaleInfo[] = [
  { code: 'en', name: 'English' },
  { code: 'de', name: 'Deutsch' },
  { code: 'es', name: 'Español' },
  { code: 'fr', name: 'Français' },
  { code: 'it', name: 'Italiano' },
  { code: 'nl', name: 'Nederlands' },
  { code: 'nb', name: 'Norsk bokmål' },
  { code: 'nn', name: 'Norsk nynorsk' },
  { code: 'he', name: 'עברית' },
];

/** Key within the app storage prefix. */
export const LOCALE_STORAGE_KEY = 'locale';

type OtherLocale = Exclude<Locale, 'en'>;

/**
 * What showing a language does to the saved choice: `pick` saves it, `browser` clears it so the
 * app follows the browser language, `startup` leaves the storage as it is.
 */
type Origin = 'pick' | 'browser' | 'startup';

/** One lazy loader per non-English catalogue; Vite turns each into its own chunk. */
const loaders: Record<OtherLocale, () => Promise<{ default: Catalog }>> = {
  de: () => import('./locales/de'),
  es: () => import('./locales/es'),
  fr: () => import('./locales/fr'),
  it: () => import('./locales/it'),
  nl: () => import('./locales/nl'),
  nb: () => import('./locales/nb'),
  nn: () => import('./locales/nn'),
  he: () => import('./locales/he'),
};

const PLACEHOLDER = /\{([a-zA-Z0-9_]+)\}/g;
const isDevelopment = import.meta.env.DEV;

let locale = $state<Locale>(DEFAULT_LOCALE);
/** True while no language is saved, so the app shows the browser language. */
let followingBrowser = $state(true);
/** Whether the browser's `languagechange` is listened to (from the first `initLocale()`). */
let watchingBrowser = false;
/** Counts the browser's `languagechange` events, so a component reading the language reacts. */
let browserLanguageChanges = $state(0);
/** The latest `setLocale()` request while it is loading, 0 when none is. */
let pickRequest = 0;
// The catalogue is always replaced whole, never changed in place: no deep proxy is needed.
let catalog = $state.raw<Catalog>(en);
/** The selected language's catalogue, kept while a test shows another one. */
let selectedCatalog: Catalog = en;

/** Monotonic id of the language requests, in the order they were made. */
let localeRequest = 0;

/**
 * The start-up request (`initLocale()`) still waiting for its turn, 0 when there is none. Only
 * the latest request is applied, with one exception: when every request made after the start-up
 * one ended unapplied (it failed, or it loaded but a newer one replaced it), the start-up language
 * is applied after all, so failed `setLocale()` calls do not leave the UI in English.
 */
let startupRequest = 0;
/** How many requests made after the start-up one have ended unapplied. */
let unappliedAfterStartup = 0;
/** The start-up catalogue when it loaded while a newer request was still loading. */
let parkedStartup: { next: Locale; catalog: Catalog } | null = null;

/** The language currently shown. Reactive when read from a component or a template. */
export function getLocale(): Locale {
  return locale;
}

/**
 * True while no language is saved and the app follows the browser language. Reactive when read
 * from a component or a template.
 */
export function isFollowingBrowser(): boolean {
  return followingBrowser;
}

export function isLocale(value: unknown): value is Locale {
  return LOCALES.some((entry) => entry.code === value);
}

function resolve(source: Catalog, key: string): Message | undefined {
  let node: unknown = source;
  for (const part of key.split('.')) {
    if (!isRecord(node)) return undefined;
    node = node[part];
  }
  return typeof node === 'string' || isPluralMessage(node) ? node : undefined;
}

function interpolate(text: string, params: Readonly<Record<string, string | number>>): string {
  // One pass: a value is inserted as typed, even when it contains `{name}` or `$&`. Only a
  // numeric `count` is written in the language's own format (1.234 in German, 1 234 in French):
  // other numbers may be ports, years or codes, which must not get group separators.
  return text.replace(PLACEHOLDER, (placeholder, name: string) => {
    if (!Object.prototype.hasOwnProperty.call(params, name)) return placeholder;
    const value = params[name];
    return name === 'count' && typeof value === 'number' ? formatNumber(value) : String(value);
  });
}

/**
 * The languages `Intl` gets for `code`, best first. Chromium has no number, date or name data for
 * Nynorsk (its ICU keeps `nn` as an accept language only), and would fall back to the browser's
 * language: Bokmål comes next instead. A browser with `nn` data keeps using it.
 */
export function intlLocales(code: Locale = locale): Locale[] {
  return code === 'nn' ? ['nn', 'nb'] : [code];
}

/**
 * Picks the plural form with the rules of `rulesLocale`: the language the text is written in,
 * which is English for a fallback text.
 */
function selectPlural(
  message: PluralMessage,
  params: Readonly<Record<string, string | number>>,
  rulesLocale: Locale,
): string {
  const count = params.count;
  if (typeof count !== 'number') {
    if (isDevelopment) {
      console.warn('[i18n] A plural message was used without a numeric "count" parameter.');
    }
    return interpolate(message.other, params);
  }
  const category = new Intl.PluralRules(intlLocales(rulesLocale)).select(count);
  return interpolate(message[category] ?? message.other, params);
}

/**
 * Translate `key`, interpolating `{name}` placeholders from `params`.
 *
 * A plural message picks its form from `params.count` with `Intl.PluralRules`. A numeric `count`
 * is written in the language's format; every other value is inserted as given, so format a
 * quantity with {@link formatNumber} first and pass ports, years, ids or codes as they are.
 * A key missing from the selected catalogue falls back to English (with a dev warning), and a
 * key known nowhere returns itself so the screen shows what is wrong instead of staying blank.
 */
export function t(key: MessageKey, params: Readonly<Record<string, string | number>> = {}): string {
  const message = resolve(catalog, key);
  if (message === undefined) {
    const fallback = resolve(en, key);
    if (fallback === undefined) {
      if (isDevelopment) console.warn(`[i18n] Unknown translation key "${key}".`);
      return key;
    }
    if (isDevelopment) {
      console.warn(`[i18n] Missing key "${key}" in "${locale}"; using English.`);
    }
    return typeof fallback === 'string'
      ? interpolate(fallback, params)
      : selectPlural(fallback, params, 'en');
  }
  return typeof message === 'string'
    ? interpolate(message, params)
    : selectPlural(message, params, locale);
}

async function loadCatalog(next: Locale): Promise<Catalog> {
  return next === 'en' ? en : (await loaders[next]()).default;
}

function show(next: Locale, nextCatalog: Catalog, origin: Origin): void {
  catalog = nextCatalog;
  selectedCatalog = nextCatalog;
  locale = next;
  if (typeof document !== 'undefined') {
    document.documentElement.lang = next;
    document.documentElement.dir = next === 'he' ? 'rtl' : 'ltr';
  }
  if (origin === 'pick') appStorage().set(LOCALE_STORAGE_KEY, next);
  if (origin === 'browser') appStorage().remove(LOCALE_STORAGE_KEY);
  if (origin !== 'startup') followingBrowser = origin === 'browser';
}

/** True when every request made after the start-up one has ended unapplied. */
function onlyUnappliedSinceStartup(): boolean {
  return localeRequest - startupRequest === unappliedAfterStartup;
}

/**
 * Counts a request made after the start-up one that ended unapplied, and shows the parked
 * start-up language when no later request is left that could still be applied.
 */
function settleAfterStartup(request: number): void {
  if (startupRequest === 0 || request <= startupRequest) return;
  unappliedAfterStartup += 1;
  if (!parkedStartup || !onlyUnappliedSinceStartup()) return;
  show(parkedStartup.next, parkedStartup.catalog, 'startup');
  startupRequest = 0;
  parkedStartup = null;
}

/**
 * Load and apply a catalogue. The state, `<html lang dir>` and the saved preference all change
 * together, and only for the latest request: a slower import finishing after a newer request
 * changes nothing. A failed import throws before anything is touched. The start-up request is
 * the one exception, see {@link startupRequest}.
 */
async function applyLocale(next: Locale, request: number, origin: Origin): Promise<boolean> {
  let nextCatalog: Catalog;
  try {
    nextCatalog = await loadCatalog(next);
  } catch (error) {
    settleAfterStartup(request);
    throw error;
  }

  if (request === localeRequest || (request === startupRequest && onlyUnappliedSinceStartup())) {
    show(next, nextCatalog, origin);
    startupRequest = 0;
    parkedStartup = null;
    return true;
  }
  if (request === startupRequest) parkedStartup = { next, catalog: nextCatalog };
  else settleAfterStartup(request);
  return false;
}

function readStoredLocale(): Locale | null {
  const stored = appStorage().get(LOCALE_STORAGE_KEY);
  return isLocale(stored) ? stored : null;
}

/** A browser language's code as the app names it: `no`, Norwegian without a written form, is Bokmål. */
function baseLanguage(tag: string): string {
  const base = tag.toLowerCase().split('-')[0];
  return base === 'no' ? 'nb' : base;
}

/**
 * The first browser language the app has, else English (`fr-CA` → `fr`). Reactive when read
 * from a component, once `initLocale()` listens to the browser's changes.
 */
export function detectBrowserLocale(): Locale {
  void browserLanguageChanges;
  if (typeof navigator === 'undefined') return DEFAULT_LOCALE;
  const tags = navigator.languages?.length ? navigator.languages : [navigator.language];
  for (const tag of tags) {
    const base = baseLanguage(tag);
    if (isLocale(base)) return base;
  }
  return DEFAULT_LOCALE;
}

/**
 * Load a language, remember it and set `<html lang dir>`.
 *
 * When calls overlap, the last one wins: an earlier catalogue that finishes later is ignored,
 * even when the last one fails. A catalogue that fails to load leaves the current language and
 * the stored choice untouched, and the error is rethrown. The language `initLocale()` is still
 * loading is the one exception: it is applied (not stored) when no later request was applied.
 *
 * @throws when `next` is not one of the supported language codes, or when its catalogue
 * cannot be loaded.
 */
export async function setLocale(next: Locale): Promise<void> {
  if (!isLocale(next)) throw new Error(`Unsupported locale "${String(next)}".`);
  const request = ++localeRequest;
  pickRequest = request;
  try {
    await applyLocale(next, request, 'pick');
  } finally {
    if (pickRequest === request) pickRequest = 0;
  }
}

/**
 * Forget the saved language and show the browser language, else English, as at a first start.
 * It follows the same rules as {@link setLocale}: the last request wins, and a catalogue that
 * fails to load keeps the current language and the saved choice, and rejects.
 */
export async function followBrowserLocale(): Promise<void> {
  const request = ++localeRequest;
  await applyLocale(detectBrowserLocale(), request, 'browser');
}

/**
 * While no language is saved, a change of the browser (or system) language shows the new one.
 * One that cannot be loaded keeps the language shown; Settings then offers "System" again. A
 * language picked and still loading wins: the change is not followed then.
 */
function watchBrowserLanguage(): void {
  if (watchingBrowser || typeof window === 'undefined') return;
  watchingBrowser = true;
  window.addEventListener('languagechange', () => {
    browserLanguageChanges += 1;
    if (followingBrowser && pickRequest === 0) followBrowserLocale().catch(() => undefined);
  });
}

/**
 * Start the UI in the saved language, else the browser language, else English.
 * The browser's choice is not persisted until the user picks a language. A concurrent
 * `setLocale` (or another `initLocale`) started later wins; when every later request ends
 * unapplied (failed, or replaced by a newer one), this language is shown after all (and the
 * promise may then already have resolved with the language shown before). From then on, while
 * no language is saved, a change of the browser language is followed.
 *
 * @throws when the chosen language's catalogue cannot be loaded; the UI then stays in English.
 * Callers at start-up should catch it and go on.
 */
export async function initLocale(): Promise<Locale> {
  watchBrowserLanguage();
  const stored = readStoredLocale();
  // Set now, so a start-up catalogue that fails does not show "System" for a saved language.
  followingBrowser = stored === null;
  const next = stored ?? detectBrowserLocale();
  const request = ++localeRequest;
  startupRequest = request;
  unappliedAfterStartup = 0;
  parkedStartup = null;
  const applied = await applyLocale(next, request, 'startup');
  return applied ? next : getLocale();
}

/** Number in the current language, e.g. `1 234` in French and `1,234` in English. */
export function formatNumber(value: number, options?: Intl.NumberFormatOptions): string {
  return new Intl.NumberFormat(intlLocales(), options).format(value);
}

/** Date in the current language; pass `options` to choose date, time or both. */
export function formatDate(value: Date | number, options?: Intl.DateTimeFormatOptions): string {
  return new Intl.DateTimeFormat(intlLocales(), options).format(value);
}

/** A list in the current language: "A, B and C", or with `disjunction` "A, B or C". */
export function formatList(
  items: readonly string[],
  type: Intl.ListFormatType = 'conjunction',
): string {
  return new Intl.ListFormat(intlLocales(), { type }).format(items);
}

/** Relative time, e.g. `formatRelativeTime(-2, 'hour')` → "2 hours ago". */
export function formatRelativeTime(
  value: number,
  unit: Intl.RelativeTimeFormatUnit,
  options?: Intl.RelativeTimeFormatOptions,
): string {
  return new Intl.RelativeTimeFormat(intlLocales(), options).format(value, unit);
}

/** A country's name in the current language (`DE` is "Germany"), or the code when `Intl` has none. */
export function formatRegion(code: string): string {
  try {
    return new Intl.DisplayNames(intlLocales(), { type: 'region' }).of(code) ?? code;
  } catch {
    return code;
  }
}

/**
 * Tests only: render with `testCatalog` (for example `pseudoCatalog` from `./pseudo`) instead of
 * the selected language, to catch hard-coded text; `null` goes back to the selected language.
 * A later `setLocale()` replaces the test catalogue. Throws outside Vitest. Nothing in the app
 * imports it, so the build drops it.
 */
export function useCatalogForTests(testCatalog: Catalog | null): void {
  if (import.meta.env.MODE !== 'test') {
    throw new Error('useCatalogForTests() is only available in tests.');
  }
  catalog = testCatalog ?? selectedCatalog;
}
