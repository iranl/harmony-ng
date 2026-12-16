import { beforeEach, describe, expect, it, vi } from 'vitest';
import {
  detectBrowserLocale,
  formatDate,
  formatNumber,
  followBrowserLocale,
  formatRegion,
  formatRelativeTime,
  intlLocales,
  getLocale,
  initLocale,
  isFollowingBrowser,
  isLocale,
  LOCALE_STORAGE_KEY,
  setLocale,
  t,
} from './index.svelte';
import { APP_STORAGE_PREFIX } from '../services/storage';
import type { Locale, MessageKey } from './index.svelte';

const STORED_LOCALE = `${APP_STORAGE_PREFIX}${LOCALE_STORAGE_KEY}`;

const loads = vi.hoisted(() => ({ de: 0, es: 0, fr: 0, it: 0, nl: 0 }));

vi.mock('./locales/de', async () => {
  loads.de += 1;
  const { default: en } = await import('./locales/en');
  return { default: { ...en, actions: { ...en.actions, save: 'Speichern (Test)' } } };
});

vi.mock('./locales/es', async () => {
  loads.es += 1;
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
  const { default: en } = await import('./locales/en');
  return { default: { ...en } };
});

vi.mock('./locales/nl', async () => {
  loads.nl += 1;
  const { default: en } = await import('./locales/en');
  return { default: { ...en, actions: { ...en.actions, save: 'Opslaan (Test)' } } };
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

  it('still fills the placeholders when the count is not a number', () => {
    vi.spyOn(console, 'warn').mockImplementation(() => {});
    expect(t('counts.activities', { count: '3' })).toBe('3 activities');
  });

  it('writes the count in the language number format', async () => {
    expect(t('counts.activities', { count: 1234 })).toBe('1,234 activities');

    await setLocale('de');

    expect(t('counts.activities', { count: 1234 })).toBe('1.234 activities');
  });

  it('inserts other numbers as given: they may be ports, years or codes', async () => {
    await setLocale('de');

    expect(t('errors.generic', { error: 8089 })).toContain('8089');
    expect(t('errors.generic', { error: 2026 })).toContain('2026');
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

  it('accepts the eight languages only', () => {
    expect(isLocale('de')).toBe(true);
    expect(isLocale('nn')).toBe(true);
    expect(isLocale('no')).toBe(false);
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

  it('reads Norwegian: Bokmål and Nynorsk by their codes, `no` as Bokmål', async () => {
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['nn-NO', 'en']);
    expect(detectBrowserLocale()).toBe('nn');
    languages.mockReturnValue(['no', 'en']);
    expect(detectBrowserLocale()).toBe('nb');
    languages.mockReturnValue(['nb-NO']);
    await expect(initLocale()).resolves.toBe('nb');
    expect(document.documentElement.lang).toBe('nb');
    expect(t('nav.devices')).toBe('Enheter');
    await setLocale('nn');
    expect(t('nav.devices')).toBe('Einingar');
  });

  it('forgets the saved language and follows the browser language', async () => {
    vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['fr-CA', 'en']);
    await setLocale('de');
    expect(isFollowingBrowser()).toBe(false);

    await followBrowserLocale();

    expect(getLocale()).toBe('fr');
    expect(document.documentElement.lang).toBe('fr');
    expect(localStorage.getItem(STORED_LOCALE)).toBeNull();
    expect(isFollowingBrowser()).toBe(true);

    await setLocale('it');
    expect(isFollowingBrowser()).toBe(false);
  });

  it('follows a change of the browser language while no language is saved', async () => {
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['fr-CA']);
    await followBrowserLocale();
    await initLocale();
    expect(getLocale()).toBe('fr');

    languages.mockReturnValue(['de-DE']);
    window.dispatchEvent(new Event('languagechange'));
    await vi.waitFor(() => expect(getLocale()).toBe('de'));
    expect(localStorage.getItem(STORED_LOCALE)).toBeNull();

    await setLocale('it');
    languages.mockReturnValue(['nl-NL']);
    window.dispatchEvent(new Event('languagechange'));
    await new Promise((resolve) => setTimeout(resolve, 20));
    expect(getLocale()).toBe('it');
  });

  it('follows the browser at start-up only when no language is saved', async () => {
    await setLocale('de');
    localStorage.clear();
    await initLocale();
    expect(isFollowingBrowser()).toBe(true);

    localStorage.setItem(STORED_LOCALE, 'it');
    await initLocale();
    expect(isFollowingBrowser()).toBe(false);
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

  it('names a country in the current language, and gives back a code it cannot read', async () => {
    expect(formatRegion('DE')).toBe('Germany');
    await setLocale('fr');
    expect(formatRegion('DE')).toBe('Allemagne');
    expect(formatRegion('not a code')).toBe('not a code');
  });

  it('formats Nynorsk as Bokmål where the browser has no Nynorsk data', async () => {
    expect(intlLocales('fr')).toEqual(['fr']);
    await setLocale('nn');
    expect(intlLocales()).toEqual(['nn', 'nb']);
    const made: unknown[] = [];
    for (const name of [
      'NumberFormat',
      'DateTimeFormat',
      'RelativeTimeFormat',
      'DisplayNames',
    ] as const) {
      const real = Intl[name];
      vi.spyOn(Intl, name).mockImplementation(function (this: unknown, ...args: unknown[]) {
        made.push(args[0]);
        return Reflect.construct(real, args);
      } as never);
    }
    formatNumber(1);
    formatDate(0);
    formatRelativeTime(-1, 'hour');
    formatRegion('DE');
    expect(made).toEqual([
      ['nn', 'nb'],
      ['nn', 'nb'],
      ['nn', 'nb'],
      ['nn', 'nb'],
    ]);
  });
});
