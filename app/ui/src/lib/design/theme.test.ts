import { describe, expect, it, vi } from 'vitest';
import { THEME_PLUGIN_STORAGE_KEY } from './app-theme';
import {
  THEME_STORAGE_KEY,
  createThemeStore,
  initTheme,
  isThemePreference,
  resolveTheme,
} from './theme.svelte.js';

function createStorage(initial: Record<string, string> = {}) {
  const values = new Map(Object.entries(initial));

  return {
    get: vi.fn((key: string) => values.get(key) ?? null),
    set: vi.fn((key: string, value: string) => {
      values.set(key, value);
    }),
    value: (key: string) => values.get(key),
  };
}

function createMediaQuery(initial: boolean) {
  let listener: ((event: MediaQueryListEvent) => void) | null = null;

  const removeEventListener = vi.fn(() => {
    listener = null;
  });

  const query = {
    matches: initial,
    media: '(prefers-color-scheme: dark)',
    addEventListener: (
      _type: string,
      callback: EventListenerOrEventListenerObject | null,
    ): void => {
      listener = callback as ((event: MediaQueryListEvent) => void) | null;
    },
    removeEventListener,
  } as unknown as MediaQueryList;

  return {
    query,
    setMatches(matches: boolean): void {
      (query as unknown as { matches: boolean }).matches = matches;
      listener?.({ matches } as MediaQueryListEvent);
    },
    removeEventListener,
  };
}

describe('resolveTheme', () => {
  it('resolves system to the current system preference', () => {
    expect(resolveTheme('system', true)).toBe('dark');
    expect(resolveTheme('system', false)).toBe('light');
  });

  it('resolves system to dark when the system preference is unknown', () => {
    expect(resolveTheme('system', null)).toBe('dark');
  });

  it('resolves a manual preference to itself', () => {
    expect(resolveTheme('dark', false)).toBe('dark');
    expect(resolveTheme('light', true)).toBe('light');
  });
});

describe('isThemePreference', () => {
  it('accepts the four preferences only', () => {
    expect(isThemePreference('system')).toBe(true);
    expect(isThemePreference('dark')).toBe(true);
    expect(isThemePreference('light')).toBe(true);
    expect(isThemePreference('signature')).toBe(true);
    expect(isThemePreference('sepia')).toBe(false);
    expect(isThemePreference(null)).toBe(false);
  });
});

describe('createThemeStore', () => {
  it('follows a dark system theme by default', () => {
    const root = document.createElement('div');
    const media = createMediaQuery(true);

    const store = createThemeStore({
      root,
      storage: createStorage(),
      matchMedia: () => media.query,
    });

    expect(store.preference).toBe('system');
    expect(store.resolved).toBe('dark');
    expect(root.dataset.theme).toBe('dark');
    expect(root.style.colorScheme).toBe('dark');
  });

  it('follows up when the system preference changes', () => {
    const root = document.createElement('div');
    const media = createMediaQuery(true);
    const store = createThemeStore({
      root,
      storage: createStorage(),
      matchMedia: () => media.query,
    });

    media.setMatches(false);

    expect(store.resolved).toBe('light');
    expect(root.dataset.theme).toBe('light');
  });

  it('reads a stored manual preference', () => {
    const root = document.createElement('div');
    const storage = createStorage({ [THEME_STORAGE_KEY]: 'light' });
    const store = createThemeStore({
      root,
      storage,
      matchMedia: () => createMediaQuery(true).query,
    });

    expect(storage.get).toHaveBeenCalledWith(THEME_STORAGE_KEY);
    expect(store.preference).toBe('light');
    expect(store.resolved).toBe('light');
    expect(root.dataset.theme).toBe('light');
  });

  it('ignores an unknown stored value', () => {
    const root = document.createElement('div');
    const storage = createStorage({ [THEME_STORAGE_KEY]: 'sepia' });
    const store = createThemeStore({ root, storage, matchMedia: null });

    expect(store.preference).toBe('system');
    expect(store.resolved).toBe('dark');
  });

  it('defaults to dark when matchMedia is unavailable', () => {
    const root = document.createElement('div');
    const store = createThemeStore({
      root,
      storage: createStorage(),
      matchMedia: null,
    });

    expect(store.preference).toBe('system');
    expect(store.resolved).toBe('dark');
    expect(root.dataset.theme).toBe('dark');
  });

  it('persists a manual choice and applies it', () => {
    const root = document.createElement('div');
    const storage = createStorage();
    const media = createMediaQuery(true);
    const store = createThemeStore({
      root,
      storage,
      matchMedia: () => media.query,
    });

    store.setPreference('light');

    expect(store.preference).toBe('light');
    expect(store.resolved).toBe('light');
    expect(root.dataset.theme).toBe('light');
    expect(storage.value(THEME_STORAGE_KEY)).toBe('light');
    expect(storage.set).toHaveBeenCalledWith(THEME_STORAGE_KEY, 'light');

    store.setPreference('dark');
    expect(storage.value(THEME_STORAGE_KEY)).toBe('dark');
    expect(root.dataset.theme).toBe('dark');
  });

  it('applies a preference without saving it when asked', () => {
    const root = document.createElement('div');
    const storage = createStorage();
    const store = createThemeStore({ root, storage, matchMedia: null });

    store.setPreference('light', { persist: false });

    expect(root.dataset.theme).toBe('light');
    expect(storage.set).not.toHaveBeenCalled();
  });

  it('does not follow the system once a manual theme is chosen', () => {
    const root = document.createElement('div');
    const media = createMediaQuery(true);
    const store = createThemeStore({
      root,
      storage: createStorage(),
      matchMedia: () => media.query,
    });

    store.setPreference('light');
    media.setMatches(true);

    expect(store.resolved).toBe('light');
    expect(root.dataset.theme).toBe('light');
  });

  it('stops listening after destroy', () => {
    const root = document.createElement('div');
    const media = createMediaQuery(true);
    const store = createThemeStore({
      root,
      storage: createStorage(),
      matchMedia: () => media.query,
    });

    store.destroy();
    media.setMatches(false);

    expect(store.resolved).toBe('dark');
    expect(root.dataset.theme).toBe('dark');
    expect(media.removeEventListener).toHaveBeenCalled();
  });
});

describe('initTheme', () => {
  it('creates one store for the app and applies it to the document', () => {
    localStorage.clear();

    const first = initTheme();
    const second = initTheme();

    expect(second).toBe(first);
    expect(first.preference).toBe('system');
    expect(document.documentElement.dataset.theme).toBe('dark');
  });
});

describe('app theme plugins', () => {
  const ocean = {
    id: 'ocean',
    name: 'Ocean',
    base: 'light' as const,
    tokens: { '--canvas': '#101820', '--primary': 'rgb(64 160 255)' },
  };

  it('accepts a plugin theme preference', () => {
    expect(isThemePreference('plugin:ocean')).toBe(true);
    expect(isThemePreference('plugin:')).toBe(false);
    expect(resolveTheme('plugin:ocean', true, 'light')).toBe('light');
    expect(resolveTheme('plugin:ocean', false)).toBe('dark');
  });

  it("applies a theme of the Hub's list over its base, and saves a copy", () => {
    const root = document.createElement('div');
    const storage = createStorage();
    const store = createThemeStore({ root, storage, matchMedia: null });

    store.setPreference('plugin:ocean');
    expect(store.preference).toBe('system'); // not offered by the Hub yet

    store.setAppThemes([ocean]);
    store.setPreference('plugin:ocean');

    expect(root.dataset.theme).toBe('light');
    expect(root.style.colorScheme).toBe('light');
    expect(root.style.getPropertyValue('--canvas')).toBe('#101820');
    expect(storage.value(THEME_STORAGE_KEY)).toBe('plugin:ocean');
    expect(JSON.parse(storage.value(THEME_PLUGIN_STORAGE_KEY) ?? '')).toEqual(ocean);

    store.setPreference('dark');
    expect(root.dataset.theme).toBe('dark');
    expect(root.style.getPropertyValue('--canvas')).toBe('');
    expect(storage.value(THEME_PLUGIN_STORAGE_KEY)).toBe('');
  });

  it('starts with the saved copy, then takes the Hub’s colours, or shows System while it is not listed', () => {
    const root = document.createElement('div');
    const storage = createStorage({
      [THEME_STORAGE_KEY]: 'plugin:ocean',
      [THEME_PLUGIN_STORAGE_KEY]: JSON.stringify(ocean),
    });
    const store = createThemeStore({ root, storage, matchMedia: null });
    expect(root.dataset.theme).toBe('light');
    expect(root.style.getPropertyValue('--primary')).toBe('rgb(64 160 255)');

    store.setAppThemes([{ ...ocean, tokens: { '--canvas': '#000000' } }]);
    expect(root.style.getPropertyValue('--canvas')).toBe('#000000');
    expect(root.style.getPropertyValue('--primary')).toBe('');

    store.setAppThemes([]);
    expect(store.preference).toBe('system');
    expect(root.dataset.theme).toBe('dark');
    expect(root.style.getPropertyValue('--canvas')).toBe('');
    // the choice stays saved: a theme missing only while it is updated comes back
    expect(storage.value(THEME_STORAGE_KEY)).toBe('plugin:ocean');
    expect(store.missing).toBe('plugin:ocean');
    // its colours do not: the next start is System from the first paint, and still waits for it
    expect(storage.value(THEME_PLUGIN_STORAGE_KEY)).toBe('');
    const nextRoot = document.createElement('div');
    const next = createThemeStore({
      root: nextRoot,
      storage,
      matchMedia: () => createMediaQuery(false).query,
    });
    expect(nextRoot.dataset.theme).toBe('light');
    expect(next.preference).toBe('system');
    expect(next.missing).toBe('plugin:ocean');
    store.setAppThemes([ocean]);
    expect(store.missing).toBeNull();
    expect(store.preference).toBe('plugin:ocean');
    expect(root.style.getPropertyValue('--primary')).toBe('rgb(64 160 255)');

    // a built-in theme picked meanwhile ends the wait
    store.setAppThemes([]);
    store.setPreference('dark');
    store.setAppThemes([ocean]);
    expect(store.preference).toBe('dark');
  });

  it('takes off what the first-paint script set from a damaged copy', () => {
    const root = document.createElement('div');
    root.style.setProperty('--canvas', '#123456');
    const storage = createStorage({
      [THEME_STORAGE_KEY]: 'plugin:ocean',
      [THEME_PLUGIN_STORAGE_KEY]: JSON.stringify({
        id: 'other',
        base: 'dark',
        tokens: { '--canvas': '#123456' },
      }),
    });
    createThemeStore({ root, storage, matchMedia: null });
    expect(root.style.getPropertyValue('--canvas')).toBe('');
    expect(root.dataset.theme).toBe('dark');
  });
});
