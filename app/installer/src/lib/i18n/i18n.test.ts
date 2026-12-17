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

  it('follows the language the web app shows', async () => {
    await setLocale('fr');
    expect(ti('start.title')).toBe('Installer Harmony-NG sur un Hub');
    await setLocale('nn');
    expect(ti('done.title')).toBe('Harmony-NG er installert');
  });
});
