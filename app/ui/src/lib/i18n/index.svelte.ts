/**
 * Translation helper for the new web UI.
 *
 * English is bundled so there is always a fallback. The five other catalogues are separate
 * dynamic imports: only the selected language is fetched, and Vite emits one chunk per language.
 *
 * This is a rune module (`.svelte.ts`): `locale` and `catalog` are `$state`, so `t()`,
 * `getLocale()` and the formatters stay reactive when read from a component.
 */
import { appStorage } from '../services/storage';
import { isRecord } from '../util/guards';
import en, { type Catalog, type Message, type MessageKey, type PluralMessage } from './locales/en';

export type { Catalog, Message, MessageKey, PluralMessage } from './locales/en';

export type Locale = 'en' | 'de' | 'es' | 'fr' | 'it' | 'nl';

export interface LocaleInfo {
  /** Language code used in the catalogue filename and in `<html lang>`. */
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
];

/** Key within the app storage prefix. */
export const LOCALE_STORAGE_KEY = 'locale';

type OtherLocale = Exclude<Locale, 'en'>;

/** One lazy loader per non-English catalogue; Vite turns each into its own chunk. */
const loaders: Record<OtherLocale, () => Promise<{ default: Catalog }>> = {
  de: () => import('./locales/de'),
  es: () => import('./locales/es'),
  fr: () => import('./locales/fr'),
  it: () => import('./locales/it'),
  nl: () => import('./locales/nl'),
};

const PLACEHOLDER = /\{([a-zA-Z0-9_]+)\}/g;
const isDevelopment = import.meta.env.DEV;

let locale = $state<Locale>(DEFAULT_LOCALE);
let catalog = $state<Catalog>(en);

/**
 * Monotonic id of the latest language request. A catalogue import can finish after a newer
 * request started, so its result is applied only when its request is still the latest one.
 */
let localeRequest = 0;

/** The language currently shown. Reactive when read from a component or a template. */
export function getLocale(): Locale {
  return locale;
}

export function isLocale(value: unknown): value is Locale {
  return LOCALES.some((entry) => entry.code === value);
}

function isPluralMessage(value: unknown): value is PluralMessage {
  return isRecord(value) && typeof value.other === 'string';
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
  // One pass: a value is inserted as typed, even when it contains `{name}` or `$&`.
  return text.replace(PLACEHOLDER, (placeholder, name: string) =>
    Object.prototype.hasOwnProperty.call(params, name) ? String(params[name]) : placeholder,
  );
}

function selectPlural(
  message: PluralMessage,
  params: Readonly<Record<string, string | number>>,
): string {
  const count = params.count;
  if (typeof count !== 'number') {
    if (isDevelopment) {
      console.warn('[i18n] A plural message was used without a numeric "count" parameter.');
    }
    return message.other;
  }
  const category = new Intl.PluralRules(locale).select(count);
  return interpolate(message[category] ?? message.other, params);
}

/**
 * Translate `key`, interpolating `{name}` placeholders from `params`.
 *
 * A plural message picks its form from `params.count` with `Intl.PluralRules`.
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
      : selectPlural(fallback, params);
  }
  return typeof message === 'string' ? interpolate(message, params) : selectPlural(message, params);
}

async function loadCatalog(next: Locale): Promise<Catalog> {
  return next === 'en' ? en : (await loaders[next]()).default;
}

/**
 * Load and apply a catalogue. The state, `<html lang>` and the saved preference all change
 * together, and only when `request` is still the latest one: a slower import finishing after a
 * newer request changes nothing. A failed import throws before anything is touched.
 */
async function applyLocale(next: Locale, request: number, persist: boolean): Promise<boolean> {
  const nextCatalog = await loadCatalog(next);
  if (request !== localeRequest) return false;

  catalog = nextCatalog;
  locale = next;
  if (typeof document !== 'undefined') {
    document.documentElement.lang = next;
  }
  if (persist) storeLocale(next);
  return true;
}

function readStoredLocale(): Locale | null {
  const stored = appStorage().get(LOCALE_STORAGE_KEY);
  return isLocale(stored) ? stored : null;
}

function storeLocale(next: Locale): void {
  appStorage().set(LOCALE_STORAGE_KEY, next);
}

function detectBrowserLocale(): Locale {
  if (typeof navigator === 'undefined') return DEFAULT_LOCALE;
  const tags = navigator.languages?.length ? navigator.languages : [navigator.language];
  for (const tag of tags) {
    const base = tag.toLowerCase().split('-')[0];
    if (isLocale(base)) return base;
  }
  return DEFAULT_LOCALE;
}

/**
 * Load a language, remember it and set `<html lang>`.
 *
 * When calls overlap, the last one wins: an earlier catalogue that finishes later is ignored.
 * A catalogue that fails to load leaves the current language and the stored choice untouched,
 * and the error is rethrown.
 *
 * @throws when `next` is not one of the six supported language codes, or when its catalogue
 * cannot be loaded.
 */
export async function setLocale(next: Locale): Promise<void> {
  if (!isLocale(next)) throw new Error(`Unsupported locale "${String(next)}".`);
  const request = ++localeRequest;
  await applyLocale(next, request, true);
}

/**
 * Start the UI in the saved language, else the browser language, else English.
 * The browser's choice is not persisted until the user picks a language. A concurrent
 * `setLocale` (or another `initLocale`) started later wins.
 */
export async function initLocale(): Promise<Locale> {
  const next = readStoredLocale() ?? detectBrowserLocale();
  const request = ++localeRequest;
  const applied = await applyLocale(next, request, false);
  return applied ? next : getLocale();
}

/** Number in the current language, e.g. `1 234` in French and `1,234` in English. */
export function formatNumber(value: number, options?: Intl.NumberFormatOptions): string {
  return new Intl.NumberFormat(locale, options).format(value);
}

/** Date in the current language; pass `options` to choose date, time or both. */
export function formatDate(value: Date | number, options?: Intl.DateTimeFormatOptions): string {
  return new Intl.DateTimeFormat(locale, options).format(value);
}

/** Relative time, e.g. `formatRelativeTime(-2, 'hour')` → "2 hours ago". */
export function formatRelativeTime(
  value: number,
  unit: Intl.RelativeTimeFormatUnit,
  options?: Intl.RelativeTimeFormatOptions,
): string {
  return new Intl.RelativeTimeFormat(locale, options).format(value, unit);
}
