import { appStorage, type KeyValueStorage } from '../services/storage';
import {
  THEME_PLUGIN_STORAGE_KEY,
  pluginThemeId,
  sanitizeAppTheme,
  type AppTheme,
} from './app-theme';

export type BuiltInTheme = 'system' | 'dark' | 'light' | 'signature' | 'signature-glass';
/** A built-in theme, or an app theme plugin of the Hub (`plugin:<id>`, app-theme.ts). */
export type ThemePreference = BuiltInTheme | `plugin:${string}`;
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
  /** The saved plugin theme while the Hub does not list it (System shows meanwhile), else null. */
  readonly missing: ThemePreference | null;
  /** The Hub's app themes the user can pick, once `setAppThemes` has been called. */
  readonly appThemes: readonly AppTheme[];
  /** Applies a preference and saves it, unless `persist` is false (a preview, as in the gallery). */
  setPreference(preference: ThemePreference, options?: { persist?: boolean }): void;
  /**
   * The Hub's app themes (GET /api/plugins/app-themes). A chosen plugin theme takes the Hub's
   * current colours. One the Hub does not list shows System, but stays the saved choice: a theme
   * missing only while it is updated, or from another Hub's late list, comes back with the next.
   * Its saved colours go, so the next start does not paint a theme that is gone.
   */
  setAppThemes(themes: readonly AppTheme[]): void;
  destroy(): void;
}

const DARK_QUERY = '(prefers-color-scheme: dark)';
const BUILT_IN: readonly string[] = ['system', 'dark', 'light', 'signature', 'signature-glass'];

export function isThemePreference(value: unknown): value is ThemePreference {
  return typeof value === 'string' && (BUILT_IN.includes(value) || pluginThemeId(value) !== null);
}

export function resolveTheme(
  preference: ThemePreference,
  systemPrefersDark: boolean | null,
  pluginBase?: ResolvedTheme,
): ResolvedTheme {
  if (preference === 'system') {
    return systemPrefersDark === false ? 'light' : 'dark';
  }
  if (pluginThemeId(preference) !== null) return pluginBase ?? 'dark';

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

/** The plugin theme applied last time, kept for the first paint (public/theme-boot.js). */
function readCachedTheme(
  storage: ThemeStorage | null,
  preference: ThemePreference,
): AppTheme | null {
  const id = pluginThemeId(preference);
  const text = id ? storage?.get(THEME_PLUGIN_STORAGE_KEY) : null;
  if (!text) return null;
  try {
    const theme = sanitizeAppTheme(JSON.parse(text));
    return theme?.id === id ? theme : null;
  } catch {
    return null;
  }
}

/** The custom property names in the saved plugin theme, whatever else it holds. */
function savedTokenNames(storage: ThemeStorage | null): string[] {
  const text = storage?.get(THEME_PLUGIN_STORAGE_KEY);
  if (!text) return [];
  try {
    const tokens = (JSON.parse(text) as { tokens?: unknown } | null)?.tokens;
    if (typeof tokens !== 'object' || tokens === null) return [];
    return Object.keys(tokens).filter((name) => name.startsWith('--'));
  } catch {
    return [];
  }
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
  const saved = readPreference(storage);
  const cached = readCachedTheme(storage, saved);
  const savedPlugin = pluginThemeId(saved) !== null;
  // A plugin theme without its saved colours starts as System, until the Hub lists it
  let preference = $state<ThemePreference>(savedPlugin && !cached ? 'system' : saved);
  let systemPrefersDark = $state<boolean | null>(media ? media.matches : null);
  let appThemes = $state<readonly AppTheme[]>([]);
  // The plugin theme in use: the Hub's copy once known, until then the one saved last time.
  let plugin = $state<AppTheme | null>(cached);
  // The custom properties set on root, to take them off again: at first those public/theme-boot.js
  // may have set from the saved copy, which the app may since have found unusable.
  let applied: string[] = savedTokenNames(storage);
  // The plugin theme the user chose, kept while the Hub does not list it
  let wanted = $state<ThemePreference | null>(savedPlugin ? saved : null);

  // A plain function, not $derived: the app-wide store can be created inside a component (the
  // gallery), and a derived owned by that component would go stale once it unmounts.
  const resolved = (): ResolvedTheme => resolveTheme(preference, systemPrefersDark, plugin?.base);

  function apply(): void {
    if (!root) return;
    for (const name of applied) root.style.removeProperty(name);
    applied = [];
    const theme = resolved();
    if (pluginThemeId(preference) !== null) {
      root.dataset.theme = theme;
      for (const [name, value] of Object.entries(plugin?.tokens ?? {})) {
        root.style.setProperty(name, value);
        applied.push(name);
      }
    } else {
      root.dataset.theme = preference === 'system' ? theme : preference;
    }
    root.style.colorScheme = theme;
  }

  function choose(next: ThemePreference, persist: boolean): void {
    const id = pluginThemeId(next);
    const theme = id === null ? null : (appThemes.find((t) => t.id === id) ?? null);
    if (id !== null && !theme) return; // not a theme of this Hub (any more)
    preference = next;
    plugin = theme;
    if (persist) {
      wanted = id === null ? null : next;
      storage?.set(THEME_STORAGE_KEY, next);
      storage?.set(THEME_PLUGIN_STORAGE_KEY, theme ? JSON.stringify(theme) : '');
    }
    apply();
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
    get missing() {
      return preference === 'system' ? wanted : null;
    },
    get appThemes() {
      return appThemes;
    },
    setPreference(next: ThemePreference, { persist = true }: { persist?: boolean } = {}): void {
      choose(next, persist);
    },
    setAppThemes(themes: readonly AppTheme[]): void {
      appThemes = themes;
      const target = wanted ?? (pluginThemeId(preference) !== null ? preference : null);
      if (target === null) return;
      const id = pluginThemeId(target);
      if (themes.some((t) => t.id === id)) {
        choose(target, true); // the Hub's current colours
      } else {
        // not listed (uninstalled, disabled, or only now being updated): shown as System, the
        // saved choice stays, but not its colours: the next start must not paint them
        storage?.set(THEME_PLUGIN_STORAGE_KEY, '');
        preference = 'system';
        plugin = null;
        apply();
      }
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
