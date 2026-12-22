import {
  afterEach,
  beforeEach,
  describe,
  expect,
  it,
  onTestFinished,
  vi,
  type MockInstance,
} from 'vitest';
import { APP_STORAGE_PREFIX } from '../services/storage';

/**
 * Catalogue loading: races between imports, and catalogues shaped for one test. Each test
 * registers its catalogue mocks with vi.doMock() after vi.resetModules(), so the factory, and
 * with it the latency gate, runs inside that test.
 * A vi.mock() factory that already ran in an earlier test would resolve at once and turn the
 * gate into a no-op. Each test also checks that its factories ran, so a skipped factory fails.
 */

const STORED_LOCALE = `${APP_STORAGE_PREFIX}locale`;

interface Gate {
  promise: Promise<void>;
  resolve: () => void;
  reject: (error: unknown) => void;
}

function gate(): Gate {
  let resolve!: () => void;
  let reject!: (error: unknown) => void;
  const promise = new Promise<void>((done, fail) => {
    resolve = done;
    reject = fail;
  });
  return { promise, resolve, reject };
}

const loads: Record<string, number> = {};

function mockCatalogue(code: 'de' | 'fr' | 'it', held: Gate, save: string): void {
  vi.doMock(`./locales/${code}`, async () => {
    loads[code] = (loads[code] ?? 0) + 1;
    await held.promise;
    const { default: en } = await import('./locales/en');
    return { default: { ...en, actions: { ...en.actions, save } } };
  });
}

/** A copy of the module that has loaded no language yet, as when the page opens. */
async function unstartedModule() {
  localStorage.clear();
  document.documentElement.lang = 'en';
  return import('./index.svelte');
}

/** A copy of the module that shows English, with nothing saved. */
async function freshModule() {
  const i18n = await unstartedModule();
  await i18n.setLocale('en');
  localStorage.clear();
  return i18n;
}

/**
 * Each test loads the module afresh, and each copy's `initLocale()` listens to `languagechange`:
 * the listeners are taken off after the test, so an earlier copy does not answer later events.
 */
let listen: MockInstance<typeof window.addEventListener>;

beforeEach(() => {
  listen = vi.spyOn(window, 'addEventListener');
  vi.resetModules();
  for (const key of Object.keys(loads)) delete loads[key];
  localStorage.clear();
});

afterEach(() => {
  for (const [type, listener] of listen.mock.calls) {
    if (type === 'languagechange' && listener) window.removeEventListener(type, listener);
  }
  listen.mockRestore();
  vi.doUnmock('./locales/de');
  vi.doUnmock('./locales/fr');
  vi.doUnmock('./locales/it');
});

describe('concurrent language changes', () => {
  it('applies the last request when catalogue imports finish out of order', async () => {
    const frGate = gate();
    const deGate = gate();
    mockCatalogue('fr', frGate, 'Enregistrer (Test)');
    mockCatalogue('de', deGate, 'Speichern (Test)');
    const i18n = await freshModule();

    const fr = i18n.setLocale('fr');
    const de = i18n.setLocale('de');
    await vi.waitFor(() => expect(loads).toEqual({ fr: 1, de: 1 }));

    // The first request finishes last: it must not overwrite the second one.
    deGate.resolve();
    await de;
    expect(i18n.getLocale()).toBe('de');
    expect(i18n.t('actions.save')).toBe('Speichern (Test)');

    frGate.resolve();
    await fr;

    expect(i18n.getLocale()).toBe('de');
    expect(i18n.t('actions.save')).toBe('Speichern (Test)');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('de');
    expect(document.documentElement.lang).toBe('de');
  });

  it('keeps the current language and stores nothing when a catalogue fails', async () => {
    const itGate = gate();
    mockCatalogue('it', itGate, 'Salva (Test)');
    const i18n = await freshModule();

    const pending = i18n.setLocale('it');
    const failure = expect(pending).rejects.toThrow();
    await vi.waitFor(() => expect(loads).toEqual({ it: 1 }));
    itGate.reject(new Error('network down'));
    await failure;

    expect(i18n.getLocale()).toBe('en');
    expect(i18n.t('actions.save')).toBe('Save');
    expect(localStorage.getItem(STORED_LOCALE)).toBeNull();
    expect(document.documentElement.lang).toBe('en');
  });

  it('listens to the browser language once, however often start-up runs', async () => {
    const i18n = await freshModule();

    await i18n.initLocale();
    await i18n.initLocale();

    expect(listen.mock.calls.filter(([type]) => type === 'languagechange')).toHaveLength(1);
  });

  it('keeps a language picked while it loads when the browser language changes', async () => {
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['it-IT']);
    onTestFinished(() => languages.mockRestore());
    const itGate = gate();
    const frGate = gate();
    const deGate = gate();
    mockCatalogue('it', itGate, 'Salva (Test)');
    mockCatalogue('fr', frGate, 'Enregistrer (Test)');
    mockCatalogue('de', deGate, 'Speichern (Test)');
    const i18n = await freshModule();
    itGate.resolve();
    deGate.resolve();
    await i18n.initLocale();

    const picked = i18n.setLocale('fr');
    languages.mockReturnValue(['de-DE']);
    window.dispatchEvent(new Event('languagechange'));
    frGate.resolve();
    await picked;
    await new Promise((resolve) => setTimeout(resolve, 20));

    expect(i18n.getLocale()).toBe('fr');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('fr');
    expect(loads.de).toBeUndefined();
  });

  it('keeps the latest pick when an earlier one ends before a browser language change', async () => {
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['en-GB']);
    onTestFinished(() => languages.mockRestore());
    const deGate = gate();
    const frGate = gate();
    const itGate = gate();
    mockCatalogue('de', deGate, 'Speichern (Test)');
    mockCatalogue('fr', frGate, 'Enregistrer (Test)');
    mockCatalogue('it', itGate, 'Salva (Test)');
    const i18n = await freshModule();
    itGate.resolve();
    await i18n.initLocale();

    const replaced = i18n.setLocale('de');
    const picked = i18n.setLocale('fr');
    deGate.resolve();
    await replaced;
    languages.mockReturnValue(['it-IT']);
    window.dispatchEvent(new Event('languagechange'));
    frGate.resolve();
    await picked;
    await new Promise((resolve) => setTimeout(resolve, 20));

    expect(i18n.getLocale()).toBe('fr');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('fr');
  });

  it('keeps the saved language when the browser language cannot be loaded', async () => {
    vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['it-IT']);
    const deGate = gate();
    const itGate = gate();
    mockCatalogue('de', deGate, 'Speichern (Test)');
    mockCatalogue('it', itGate, 'Salva (Test)');
    const i18n = await freshModule();
    deGate.resolve();
    await i18n.setLocale('de');

    const failure = expect(i18n.followBrowserLocale()).rejects.toThrow();
    await vi.waitFor(() => expect(loads).toEqual({ de: 1, it: 1 }));
    itGate.reject(new Error('network down'));
    await failure;

    expect(i18n.getLocale()).toBe('de');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('de');
    expect(i18n.isFollowingBrowser()).toBe(false);
  });

  it('applies a language picked while the browser language still loads', async () => {
    vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['it-IT']);
    const frGate = gate();
    const itGate = gate();
    mockCatalogue('fr', frGate, 'Enregistrer (Test)');
    mockCatalogue('it', itGate, 'Salva (Test)');
    const i18n = await freshModule();

    const browser = i18n.followBrowserLocale();
    const picked = i18n.setLocale('fr');
    await vi.waitFor(() => expect(loads).toEqual({ fr: 1, it: 1 }));
    frGate.resolve();
    await picked;
    itGate.resolve();
    await browser;

    expect(i18n.getLocale()).toBe('fr');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('fr');
    expect(i18n.isFollowingBrowser()).toBe(false);
  });

  it('starts in English, not following the browser, when the saved language fails', async () => {
    const deGate = gate();
    mockCatalogue('de', deGate, 'Speichern (Test)');
    const i18n = await unstartedModule();
    localStorage.setItem(STORED_LOCALE, 'de');

    const init = i18n.initLocale();
    await vi.waitFor(() => expect(loads).toEqual({ de: 1 }));
    deGate.reject(new Error('network down'));
    await expect(init).resolves.toBe('en');

    expect(i18n.getLocale()).toBe('en');
    expect(i18n.t('actions.save')).toBe('Save');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('de');
    expect(i18n.isFollowingBrowser()).toBe(false);
  });

  it('loads the saved language alone, without English', async () => {
    const enGate = gate();
    vi.doMock('./locales/en', async () => {
      loads.en = (loads.en ?? 0) + 1;
      await enGate.promise;
      return { default: {} };
    });
    onTestFinished(() => {
      enGate.resolve();
      vi.doUnmock('./locales/en');
    });
    vi.doMock('./locales/de', () => ({ default: { actions: { save: 'Speichern (Test)' } } }));
    const i18n = await unstartedModule();
    localStorage.setItem(STORED_LOCALE, 'de');

    await expect(i18n.initLocale()).resolves.toBe('de');

    expect(i18n.t('actions.save')).toBe('Speichern (Test)');
    expect(loads.en).toBeUndefined();
  });

  it('rejects at start-up when English cannot be loaded either', async () => {
    const deGate = gate();
    mockCatalogue('de', deGate, 'Speichern (Test)');
    vi.doMock('./locales/en', () => {
      throw new Error('network down');
    });
    onTestFinished(() => vi.doUnmock('./locales/en'));
    const i18n = await unstartedModule();
    localStorage.setItem(STORED_LOCALE, 'de');

    const failure = expect(i18n.initLocale()).rejects.toThrow();
    deGate.reject(new Error('network down'));
    await failure;
  });

  it('still applies an earlier language when a later request fails', async () => {
    const deGate = gate();
    const itGate = gate();
    mockCatalogue('de', deGate, 'Speichern (Test)');
    mockCatalogue('it', itGate, 'Salva (Test)');
    const i18n = await freshModule();
    localStorage.setItem(STORED_LOCALE, 'de');

    const init = i18n.initLocale();
    const later = i18n.setLocale('it');
    const failure = expect(later).rejects.toThrow();
    await vi.waitFor(() => expect(loads).toEqual({ de: 1, it: 1 }));

    itGate.reject(new Error('network down'));
    await failure;
    deGate.resolve();

    await expect(init).resolves.toBe('de');
    expect(i18n.getLocale()).toBe('de');
    expect(i18n.t('actions.save')).toBe('Speichern (Test)');
  });

  it('applies the start-up language that loaded first once every later request failed', async () => {
    const deGate = gate();
    const itGate = gate();
    mockCatalogue('de', deGate, 'Speichern (Test)');
    mockCatalogue('it', itGate, 'Salva (Test)');
    const i18n = await freshModule();
    localStorage.setItem(STORED_LOCALE, 'de');

    const init = i18n.initLocale();
    const later = i18n.setLocale('it');
    const failure = expect(later).rejects.toThrow();
    await vi.waitFor(() => expect(loads).toEqual({ de: 1, it: 1 }));

    deGate.resolve();
    await expect(init).resolves.toBe('en');
    expect(i18n.getLocale()).toBe('en');

    itGate.reject(new Error('network down'));
    await failure;

    expect(i18n.getLocale()).toBe('de');
    expect(i18n.t('actions.save')).toBe('Speichern (Test)');
    expect(localStorage.getItem(STORED_LOCALE)).toBe('de');
    expect(document.documentElement.lang).toBe('de');
  });

  it.each([
    ['the older request finishes first', true],
    ['the newer request fails first', false],
  ])('applies only the last setLocale() when %s', async (_case, olderFirst) => {
    const frGate = gate();
    const deGate = gate();
    mockCatalogue('fr', frGate, 'Enregistrer (Test)');
    mockCatalogue('de', deGate, 'Speichern (Test)');
    const i18n = await freshModule();

    const fr = i18n.setLocale('fr');
    const de = i18n.setLocale('de');
    const failure = expect(de).rejects.toThrow();
    await vi.waitFor(() => expect(loads).toEqual({ fr: 1, de: 1 }));

    if (olderFirst) {
      frGate.resolve();
      await fr;
      deGate.reject(new Error('network down'));
      await failure;
    } else {
      deGate.reject(new Error('network down'));
      await failure;
      frGate.resolve();
      await fr;
    }

    expect(i18n.getLocale()).toBe('en');
    expect(i18n.t('actions.save')).toBe('Save');
    expect(localStorage.getItem(STORED_LOCALE)).toBeNull();
    expect(document.documentElement.lang).toBe('en');
  });

  it.each([
    ['the start-up catalogue loads last', ['fr', 'de', 'it']],
    ['the start-up catalogue loads first', ['it', 'fr', 'de']],
    ['the replaced request loads last', ['it', 'de', 'fr']],
  ] as const)(
    'shows the start-up language, unsaved, when no later request is applied (%s)',
    async (_case, order) => {
      const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['it-IT']);
      onTestFinished(() => languages.mockRestore());
      const gates = { it: gate(), fr: gate(), de: gate() };
      mockCatalogue('it', gates.it, 'Salva (Test)');
      mockCatalogue('fr', gates.fr, 'Enregistrer (Test)');
      mockCatalogue('de', gates.de, 'Speichern (Test)');
      const i18n = await freshModule();

      const init = i18n.initLocale();
      const replaced = i18n.setLocale('fr');
      const failed = expect(i18n.setLocale('de')).rejects.toThrow();
      await vi.waitFor(() => expect(loads).toEqual({ it: 1, fr: 1, de: 1 }));

      // fr loads but de replaced it; de fails: neither is applied.
      for (const [index, code] of order.entries()) {
        // Until the last request has ended, a newer language may still come: nothing changes.
        if (index === order.length - 1) expect(i18n.getLocale()).toBe('en');
        if (code === 'de') {
          gates.de.reject(new Error('network down'));
          await failed;
        } else {
          gates[code].resolve();
          await (code === 'fr' ? replaced : init);
        }
      }

      expect(i18n.getLocale()).toBe('it');
      expect(i18n.t('actions.save')).toBe('Salva (Test)');
      expect(document.documentElement.lang).toBe('it');
      expect(localStorage.getItem(STORED_LOCALE)).toBeNull();
    },
  );
});
