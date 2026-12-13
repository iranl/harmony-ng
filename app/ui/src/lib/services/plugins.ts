import type { HubHttpClient } from './http';
import type { PluginList } from './types';

/** The Hub's plugins (docs/PLUGINS.md); admin only. */
export function getPlugins(http: Pick<HubHttpClient, 'get'>): Promise<PluginList> {
  return http.get<PluginList>('/api/plugins');
}
