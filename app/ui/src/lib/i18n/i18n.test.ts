import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import {
  formatDate,
  formatNumber,
  formatRelativeTime,
  getLocale,
  initLocale,
  isLocale,
  LOCALE_STORAGE_KEY,
  setLocale,
  t,
} from './index.svelte';
import { APP_STORAGE_PREFIX } from '../services/storage';
import type { Locale, MessageKey } from './index.svelte';

const STORED_LOCALE = `${APP_STORAGE_PREFIX}${LOCALE_STORAGE_KEY}`;

const loads = vi.hoisted(() => ({ de: 0, es: 0, fr: 0, it: 0, nl: 0 }));

/**
 * Latency gates for the mocked catalogues. Without a held gate an import resolves immediately;
 * a race test holds one to decide when that import finishes.
 */
const localeMock = vi.hoisted(() => {
  type Gate = { promise: Promise<void>; resolve: () => void; reject: (error: unknown) => void };
  const gates = new Map<string, Gate>();

  return {
    gate(code: string): Promise<void> {
      return gates.get(code)?.promise ?? Promise.resolve();
    },
    hold(code: string): Gate {
      let resolve!: () => void;
      let reject!: (error: unknown) => void;
      const promise = new Promise<void>((done, fail) => {
        resolve = done;
        reject = fail;
      });
      const entry = { promise, resolve, reject };
      gates.set(code, entry);
      return entry;
    },
    clear(): void {
      for (const entry of gates.values()) entry.resolve();
      gates.clear();
    },
  };
});

vi.mock('./locales/de', async () => {
  loads.de += 1;
  await localeMock.gate('de');
  const { default: en } = await import('./locales/en');
  return { default: { ...en, actions: { ...en.actions, save: 'Speichern (Test)' } } };
});

vi.mock('./locales/es', async () => {
  loads.es += 1;
  await localeMock.gate('es');
  const { default: en } = await import('./locales/en');
  return {
    default: {
      ...en,
      nav: {
        remote: en.nav.remote,
        activities: en.nav.activities,
        devices: en.nav.devices,
      },
      actions: { ...en.actions, save: 'Guardar (Test)' },
    },
  };
});

vi.mock('./locales/fr', async () => {
  loads.fr += 1;
  await localeMock.gate('fr');
  const { default: en } = await import('./locales/en');
  return {
    default: {
      ...en,
      counts: { activities: { one: '{count} activité', other: '{count} activités' } },
    },
  };
});

vi.mock('./locales/it', async () => {
  loads.it += 1;
  await localeMock.gate('it');
  const { default: en } = await import('./locales/en');
  return { default: { ...en } };
});

vi.mock('./locales/nl', async () => {
  loads.nl += 1;
  await localeMock.gate('nl');
  const { default: en } = await import('./locales/en');
  return { default: { ...en, actions: { ...en.actions, save: 'Opslaan (Test)' } } };
});

afterEach(() => {
  localeMock.clear();
});

beforeEach(async () => {
  localStorage.clear();
  document.documentElement.lang = '';
  await setLocale('en');
  localStorage.clear();
  vi.restoreAllMocks();
});

describe('lazy loading', () => {
  it('loads one language on demand and leaves the others out', async () => {
    expect(getLocale()).toBe('en');
    expect(loads).toEqual({ de: 0, es: 0, fr: 0, it: 0, nl: 0 });

    await setLocale('nl');

    expect(getLocale()).toBe('nl');
    expect(loads.nl).toBe(1);
    expect(loads.de + loads.es + loads.fr + loads.it).toBe(0);
    expect(t('actions.save')).toBe('Opslaan (Test)');
  });
});

describe('translation', () => {
  it('returns the English text of the first keys', () => {
    expect(t('terms.activity')).toBe('Activity');
    expect(t('terms.turn_off')).toBe('Turn off');
    expect(t('nav.remote')).toBe('Remote');
    expect(t('nav.settings')).toBe('Settings');
    expect(t('actions.show_password')).toBe('Show password');
  });

  it('interpolates placeholders in one pass', () => {
    expect(t('errors.generic', { error: 'disk full' })).toBe('Something went wrong: disk full');
    expect(t('errors.generic', { error: '$& and {name} stay as typed' })).toBe(
      'Something went wrong: $& and {name} stay as typed',
    );
  });

  it('falls back to English and warns when a key is missing', async () => {
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {});
    await setLocale('es');

    expect(t('actions.save')).toBe('Guardar (Test)');
    expect(t('nav.settings')).toBe('Settings');
    expect(warn).toHaveBeenCalledWith(expect.stringContaining('Missing key "nav.settings"'));
  });

  it('returns the key and warns when no catalogue knows it', () => {
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {});
    expect(t('terms.unknown' as MessageKey)).toBe('terms.unknown');
    expect(warn).toHaveBeenCalledWith(expect.stringContaining('Unknown translation key'));
  });
});

describe('plurals', () => {
  it('selects the form with Intl.PluralRules', () => {
    expect(t('counts.activities', { count: 0 })).toBe('0 activities');
    expect(t('counts.activities', { count: 1 })).toBe('1 activity');
    expect(t('counts.activities', { count: 2 })).toBe('2 activities');
  });

  it('follows the selected language rules', async () => {
    await setLocale('fr');
    // French treats 0 as singular.
    expect(t('counts.activities', { count: 0 })).toBe('0 activité');
    expect(t('counts.activities', { count: 2 })).toBe('2 activités');
  });

  it('uses "other" and warns when no count is given', () => {
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {});
    expect(t('counts.activities')).toBe('{count} activities');
    expect(warn).toHaveBeenCalledWith(expect.stringContaining('without a numeric "count"'));
  });
});

describe('locale', () => {
  it('persists the choice and sets <html lang>', async () => {
    await setLocale('fr');

    expect(localStorage.getItem(STORED_LOCALE)).toBe('fr');
    expect(document.documentElement.lang).toBe('fr');
  });

  it('rejects an unsupported language', async () => {
    await expect(setLocale('ja' as Locale)).rejects.toThrow('Unsupported locale "ja"');
  });

  it('accepts the six languages only', () => {
    expect(isLocale('de')).toBe(true);
    expect(isLocale('pseudo')).toBe(false);
    expect(isLocale(null)).toBe(false);
  });

  it('starts in the saved language', async () => {
    localStorage.setItem(STORED_LOCALE, 'de');

    await expect(initLocale()).resolves.toBe('de');
    expect(getLocale()).toBe('de');
    expect(document.documentElement.lang).toBe('de');
  });

  it('uses the browser language, then English, without persisting it', async () => {
    const language = vi.spyOn(navigator, 'language', 'get').mockReturnValue('fr-CA');
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['fr-CA', 'en']);

    await expect(initLocale()).resolves.toBe('fr');
    expect(localStorage.getItem(STORED_LOCALE)).toBeNull();

    language.mockReturnValue('ja-JP');
    languages.mockReturnValue(['ja-JP']);
    await expect(initLocale()).resolves.toBe('en');
  });
});

describe('formatting', () => {
  it('formats numbers, dates and relative times in the current language', async () => {
    expect(formatNumber(1234.5, { maximumFractionDigits: 1 })).toBe('1,234.5');
    expect(formatRelativeTime(-2, 'hour')).toBe('2 hours ago');

    await setLocale('de');

    expect(formatNumber(1234.5, { maximumFractionDigits: 1 })).toBe('1.234,5');
    expect(
      formatDate(new Date(Date.UTC(2024, 11, 31)), {
        timeZone: 'UTC',
        day: 'numeric',
        month: 'long',
        year: 'numeric',
      }),
    ).toBe('31. Dezember 2024');
    expect(formatRelativeTime(-2, 'hour')).toBe('vor 2 Stunden');
  });
});

describe('concurrent language changes', () => {
  it('applies the last request when catalogue imports finish out of order', async () => {
    vi.resetModules();
    const frGate = localeMock.hold('fr');
    const deGate = localeMock.hold('de');

    const i18n = await import('./index.svelte');
    localStorage.clear();
    document.documentElement.lang = '';

    const fr = i18n.setLocale('fr');
    const de = i18n.setLocale('de');

    // The first request finishes last: it must not overwrite the second one.
    deGate.resolve();
    await de;
    expect(i18n.getLocale()).toBe('de');
    expect(i18n.t('actions.save')).toBe('Speichern (Test)');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('de');
    expect(document.documentElement.lang).toBe('de');

    frGate.resolve();
    await fr;

    expect(i18n.getLocale()).toBe('de');
    expect(i18n.t('actions.save')).toBe('Speichern (Test)');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('de');
    expect(document.documentElement.lang).toBe('de');
  });

  it('keeps the current language and stores nothing when a catalogue fails', async () => {
    vi.resetModules();
    const gate = localeMock.hold('it');

    const i18n = await import('./index.svelte');
    localStorage.clear();
    document.documentElement.lang = 'en';

    const pending = i18n.setLocale('it');
    const failure = expect(pending).rejects.toThrow();
    gate.reject(new Error('network down'));
    await failure;

    expect(i18n.getLocale()).toBe('en');
    expect(i18n.t('actions.save')).toBe('Save');
    expect(localStorage.getItem(STORED_LOCALE)).toBeNull();
    expect(document.documentElement.lang).toBe('en');
  });
});
