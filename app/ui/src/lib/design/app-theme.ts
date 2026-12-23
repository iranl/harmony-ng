/**
 * App themes: Hub plugins that recolour this app (docs/PLUGINS.md, App themes). The Hub checks
 * each theme at install and lists the enabled ones at `GET /api/plugins/app-themes`; the app
 * applies a theme as inline custom properties on <html> over its base theme (Dark or Light).
 * Only the tokens below are applied, and only values the Hub would accept, so a theme can change
 * colours and corner radii but never load anything or reach a style sheet.
 */

export type AppThemeBase = 'dark' | 'light';

export interface AppTheme {
  id: string;
  name: string;
  version?: string;
  base: AppThemeBase;
  tokens: Record<string, string>;
}

/** A plugin theme's preference: `plugin:<plugin id>`. */
export const PLUGIN_THEME_PREFIX = 'plugin:';

/** Key within the app storage prefix: the last applied plugin theme, for the first paint. */
export const THEME_PLUGIN_STORAGE_KEY = 'theme-plugin';

/** The tokens a theme may set: the colours and radii of tokens.css (checked by app-theme.test.ts). */
export const APP_THEME_TOKENS: readonly string[] = [
  '--canvas',
  '--shell-background',
  '--nav',
  '--card',
  '--key',
  '--key-raised',
  '--divider',
  '--outline',
  '--text',
  '--text-variant',
  '--primary',
  '--on-primary',
  '--primary-container',
  '--on-primary-container',
  '--running',
  '--live',
  '--warning',
  '--error',
  '--power-container',
  '--on-power-container',
  '--inverse',
  '--on-inverse',
  '--scrim',
  '--key-red',
  '--key-green',
  '--key-yellow',
  '--key-blue',
  '--mark-dot',
  '--equipment-bg-glow',
  '--equipment-bg-start',
  '--equipment-bg-end',
  '--equipment-stripe',
  '--equipment-ink',
  '--equipment-kicker',
  '--equipment-key-bg',
  '--equipment-key-border',
  '--equipment-key-hover',
  '--equipment-key-pressed-bg',
  '--equipment-key-pressed-ink',
  '--radius-chip',
  '--radius-key',
  '--radius-card',
  '--radius-sheet',
];

const TOKENS = new Set(APP_THEME_TOKENS);
const ID = /^[A-Za-z0-9_-]{1,63}$/;
// The Hub's rule (plugin_defs.h app_theme_token_value_ok): a small character set, and no function
// but rgb(), rgba(), hsl() and hsla().
const VALUE = /^[A-Za-z0-9#%.,()/ -]{1,64}$/;
const FUNCTION = /([A-Za-z-]*)\(/g;
const COLOUR_FUNCTIONS = new Set(['rgb', 'rgba', 'hsl', 'hsla']);

export function isAppThemeValue(value: unknown): value is string {
  if (typeof value !== 'string' || !VALUE.test(value)) return false;
  for (const [, name] of value.matchAll(FUNCTION)) {
    if (!COLOUR_FUNCTIONS.has((name ?? '').toLowerCase())) return false;
  }
  return true;
}

export function isPluginThemeId(id: unknown): id is string {
  return typeof id === 'string' && ID.test(id);
}

/** The theme with only the tokens and values the app applies, or null when it is not a theme. */
export function sanitizeAppTheme(value: unknown): AppTheme | null {
  if (typeof value !== 'object' || value === null) return null;
  const theme = value as Record<string, unknown>;
  if (!isPluginThemeId(theme.id) || (theme.base !== 'dark' && theme.base !== 'light')) return null;
  if (typeof theme.tokens !== 'object' || theme.tokens === null) return null;
  const tokens: Record<string, string> = {};
  for (const [name, token] of Object.entries(theme.tokens as Record<string, unknown>)) {
    if (TOKENS.has(name) && isAppThemeValue(token)) tokens[name] = token;
  }
  return {
    id: theme.id,
    name: typeof theme.name === 'string' && theme.name ? theme.name : theme.id,
    ...(typeof theme.version === 'string' ? { version: theme.version } : {}),
    base: theme.base,
    tokens,
  };
}

/** The Hub's list, without the entries the app cannot use. */
export function parseAppThemes(reply: unknown): AppTheme[] {
  const list = (reply as { themes?: unknown } | null)?.themes;
  if (!Array.isArray(list)) return [];
  return list.map(sanitizeAppTheme).filter((theme): theme is AppTheme => theme !== null);
}

/** The id of a plugin theme preference, or null for a built-in theme. */
export function pluginThemeId(preference: string): string | null {
  if (!preference.startsWith(PLUGIN_THEME_PREFIX)) return null;
  const id = preference.slice(PLUGIN_THEME_PREFIX.length);
  return isPluginThemeId(id) ? id : null;
}
