import { beforeEach, describe, expect, it, vi } from 'vitest';
import { initLocale, setLocale, getLocale, t, followBrowserLocale, LOCALES } from './index.svelte';

beforeEach(async () => {
  await setLocale('en');
  localStorage.clear();
  vi.restoreAllMocks();
});

describe('Hebrew direction and persistence', () => {
  it('offers Hebrew, loads its catalog and restores LTR for every other language', async () => {
    expect(LOCALES).toContainEqual({ code: 'he', name: 'עברית' });
    for (const { code } of LOCALES.filter(({ code }) => code !== 'he')) {
      await setLocale('he');
      expect(document.documentElement.lang).toBe('he');
      expect(document.documentElement.dir).toBe('rtl');
      expect(localStorage.getItem('harmony-ng.locale')).toBe('he');
      expect(t('nav.activities')).toBe('תרחישים');
      await setLocale(code);
      expect(document.documentElement.dir).toBe('ltr');
    }
  });

  it('restores a saved Hebrew choice on startup', async () => {
    localStorage.setItem('harmony-ng.locale', 'he');
    await initLocale();
    expect(getLocale()).toBe('he');
    expect(document.documentElement.dir).toBe('rtl');
    expect(localStorage.getItem('harmony-ng.locale')).toBe('he');
  });

  it('follows he-IL without persisting it, and returns to the system language', async () => {
    vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['he-IL', 'en']);
    await initLocale();
    expect(getLocale()).toBe('he');
    expect(document.documentElement.dir).toBe('rtl');
    expect(localStorage.getItem('harmony-ng.locale')).toBeNull();
    await setLocale('he');
    vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['en-US']);
    await followBrowserLocale();
    expect(document.documentElement.dir).toBe('ltr');
    expect(localStorage.getItem('harmony-ng.locale')).toBeNull();
  });

  it('keeps interpolated technical data intact and handles Hebrew plurals', async () => {
    await setLocale('he');
    const value = '192.168.0.106:8089 / {name} <test>';
    expect(t('errors.generic', { error: value })).toContain(value);
    expect(t('counts.activities', { count: 1 })).toContain('תרחיש');
    expect(t('counts.activities', { count: 2 })).toContain('תרחישים');
  });
});
