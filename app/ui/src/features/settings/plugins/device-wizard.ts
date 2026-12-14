import { resolvePath, routes, type AppRoute } from '../../../lib/router/routes';

/**
 * "Add device" from a plugin card (docs/UI_INVENTORY.md 15.03) opens the device wizard on the
 * plugin's device type. The wizard is lot 12's: it is to add the route `device-new` at
 * `/devices/new`, reading `?plugin=<id>`. Until it does, there is no address to open and the
 * card shows no button, rather than one that lands on "Page not found".
 */
export const DEVICE_WIZARD_ROUTE = 'device-new';

export function addDeviceHref(
  pluginId: string,
  routeTable: readonly AppRoute[] = routes,
): string | null {
  const resolution = resolvePath('/devices/new', routeTable, []);
  if (resolution.kind !== 'route' || resolution.route.name !== DEVICE_WIZARD_ROUTE) return null;
  return `#/devices/new?plugin=${encodeURIComponent(pluginId)}`;
}
