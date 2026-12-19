import { setLocale } from '@ui/lib/i18n/index.svelte';
import { ti } from './index.svelte';

describe('ti', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('fills the placeholders and leaves unknown ones as they are', () => {
    expect(ti('start.python', { version: '3.13' })).toBe('Python 3.13 on this computer');
    expect(ti('start.python')).toBe('Python {version} on this computer');
  });

  it('supports Hebrew from the shared picker and keeps placeholders', async () => {
    await setLocale('he');
    expect(ti('start.title')).toBe('מה ברצונך להתקין?');
    expect(ti('start.python', { version: '3.13' })).toBe('Python 3.13 במחשב הזה');
    expect(document.documentElement.dir).toBe('rtl');
    await setLocale('en');
    expect(document.documentElement.dir).toBe('ltr');
  });

  it('follows the language the web app shows', async () => {
    await setLocale('fr');
    expect(ti('start.title')).toBe('Que voulez-vous installer ?');
    await setLocale('nn');
    expect(ti('done.title')).toBe('Harmony-NG er installert');
  });
});
