import type { HubHttpClient } from './http';
import type { HubSettings } from './types';

type SettingsHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** The settings a client may write (docs/API.md 1.9); a field left out keeps its stored value. */
export type HubSettingsChange = Partial<
  Omit<
    HubSettings,
    'ok' | 'update_repo_default' | 'led_night_now' | 'icon_archive_installed' | 'icon_archive_bytes'
  >
>;

/** `GET /api/settings`. */
export function getHubSettings(http: SettingsHttp): Promise<HubSettings> {
  return http.get<HubSettings>('/api/settings');
}

/** `POST /api/settings`: resolves with every setting as the Hub stored it. */
export function saveHubSettings(
  http: SettingsHttp,
  change: HubSettingsChange,
): Promise<HubSettings> {
  return http.post<HubSettings>('/api/settings', change);
}
