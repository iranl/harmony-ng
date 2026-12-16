import { fillPattern } from '../../../lib/router/match';

/**
 * "Add device" from a plugin card (docs/UI_INVENTORY.md 15.03): the device wizard on the plugin's
 * device type (`device-new-plugin` in routes.ts).
 */
export function addDeviceHref(pluginId: string): string {
  return `#${fillPattern('/devices/new/plugin/:plugin', { plugin: pluginId })}`;
}
