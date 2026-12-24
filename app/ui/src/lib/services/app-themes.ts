import { parseAppThemes, type AppTheme } from '../design/app-theme';
import type { ThemeStore } from '../design/theme.svelte';
import type { HubHttpClient } from './http';

/**
 * The Hub's app themes (docs/PLUGINS.md, App themes): the enabled theme plugins, for every
 * signed-in user. A Hub from before app themes answers 404.
 */
export async function getAppThemes(http: Pick<HubHttpClient, 'get'>): Promise<AppTheme[]> {
  return parseAppThemes(await http.get<unknown>('/api/plugins/app-themes'));
}

/**
 * Gives the theme store the Hub's list. When the Hub cannot answer (signed out, out of reach, an
 * older Hub), the store keeps what it has: a chosen plugin theme stays as it was last applied.
 */
export async function refreshAppThemes(
  http: Pick<HubHttpClient, 'get' | 'baseUrl'>,
  theme: Pick<ThemeStore, 'setAppThemes'>,
): Promise<void> {
  const { baseUrl } = http;
  let themes: AppTheme[];
  try {
    themes = await getAppThemes(http);
  } catch {
    return;
  }
  // Another Hub meanwhile: this list is the previous Hub's
  if (http.baseUrl !== baseUrl) return;
  theme.setAppThemes(themes);
}
