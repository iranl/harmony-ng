import { appStorage, type KeyValueStorage } from '../services/storage';

export type ThemePreference = 'system' | 'dark' | 'light' | 'signature' | 'signature-glass';
export type ResolvedTheme = 'dark' | 'light';

/** Key within the app storage prefix. */
export const THEME_STORAGE_KEY = 'theme';

type ThemeStorage = Pick<KeyValueStorage, 'get' | 'set'>;

export interface ThemeEnvironment {
  /** The element that receives data-theme; <html> by default. */
  root: HTMLElement | null;
  /** The app storage by default; null keeps the preference in memory only. */
  storage: ThemeStorage | null;
  /** window.matchMedia by default; null disables system theme tracking. */
  matchMedia: ((query: string) => MediaQueryList) | null;
}

export interface ThemeStore {
  readonly preference: ThemePreference;
  readonly resolved: ResolvedTheme;
  /** Applies a preference and saves it, unless `persist` is false (a preview, as in the gallery). */
  setPreference(preference: ThemePreference, options?: { persist?: boolean }): void;
  destroy(): void;
}

const DARK_QUERY = '(prefers-color-scheme: dark)';

export function isThemePreference(value: unknown): value is ThemePreference {
  return (
    value === 'signature' ||
    value === 'signature-glass' ||
    value === 'system' ||
    value === 'dark' ||
    value === 'light'
  );
}

export function resolveTheme(
  preference: ThemePreference,
  systemPrefersDark: boolean | null,
): ResolvedTheme {
  if (preference === 'system') {
    return systemPrefersDark === false ? 'light' : 'dark';
  }

  return preference === 'light' ? 'light' : 'dark';
}

function defaultRoot(): HTMLElement | null {
  return typeof document === 'undefined' ? null : document.documentElement;
}

function defaultMatchMedia(): ((query: string) => MediaQueryList) | null {
  if (typeof window === 'undefined' || typeof window.matchMedia !== 'function') {
    return null;
  }

  return window.matchMedia.bind(window);
}

function readPreference(storage: ThemeStorage | null): ThemePreference {
  const stored = storage?.get(THEME_STORAGE_KEY);
  return isThemePreference(stored) ? stored : 'system';
}

/**
 * Creates a theme store. The options exist so tests can supply their own root,
 * storage and media query; the application uses the defaults.
 */
export function createThemeStore(environment: Partial<ThemeEnvironment> = {}): ThemeStore {
  const root = 'root' in environment ? environment.root : defaultRoot();
  const storage = 'storage' in environment ? (environment.storage ?? null) : appStorage();
  const matchMedia =
    'matchMedia' in environment ? (environment.matchMedia ?? null) : defaultMatchMedia();

  const media = matchMedia?.(DARK_QUERY) ?? null;
  let preference = $state<ThemePreference>(readPreference(storage));
  let systemPrefersDark = $state<boolean | null>(media ? media.matches : null);

  // A plain function, not $derived: the app-wide store can be created inside a component (the
  // gallery), and a derived owned by that component would go stale once it unmounts.
  const resolved = (): ResolvedTheme => resolveTheme(preference, systemPrefersDark);

  function apply(): void {
    if (!root) return;
    const theme = resolved();
    root.dataset.theme = preference === 'system' ? theme : preference;
    root.style.colorScheme = theme;
  }

  function onSystemChange(event: MediaQueryListEvent): void {
    systemPrefersDark = event.matches;
    if (preference === 'system') apply();
  }

  media?.addEventListener('change', onSystemChange);
  apply();

  return {
    get preference() {
      return preference;
    },
    get resolved() {
      return resolved();
    },
    setPreference(next: ThemePreference, { persist = true }: { persist?: boolean } = {}): void {
      preference = next;
      if (persist) storage?.set(THEME_STORAGE_KEY, next);
      apply();
    },
    destroy(): void {
      media?.removeEventListener('change', onSystemChange);
    },
  };
}

let instance: ThemeStore | null = null;

/** The application-wide store, created on first call and following the system until the user picks. */
export function initTheme(): ThemeStore {
  instance ??= createThemeStore();
  return instance;
}
