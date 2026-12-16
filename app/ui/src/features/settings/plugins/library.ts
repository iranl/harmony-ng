import type { InstalledPlugin, MarketplacePlugin } from '../../../lib/services/types';
import { matcher } from '../../devices/devices';

/**
 * The search of the Installed and Marketplace lists: every word of the query is in the plugin's
 * name, id, description, author, device type name or version.
 */
export function pluginMatcher(
  query: string,
): (plugin: InstalledPlugin | MarketplacePlugin) => boolean {
  const words = query.trim().split(/\s+/).map(matcher);
  return (plugin) => {
    const author = 'manifest' in plugin ? plugin.manifest?.author : undefined;
    const text = [
      plugin.name,
      plugin.id,
      plugin.description,
      'author' in plugin ? plugin.author : author,
      plugin.device_definition?.display_name,
      plugin.version,
    ].join(' ');
    return words.every((matches) => matches(text));
  };
}
