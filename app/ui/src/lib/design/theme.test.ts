import { describe, expect, it, vi } from 'vitest';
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
