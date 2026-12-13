import type { HubHttpClient } from '../../../lib/services/http';
import type { ActivitiesResponse, Inventory } from '../../../lib/services/types';

/**
 * What the System page's status says about the setup: the devices, their commands and the
 * activity names. Two plain reads, until the shared inventory and activities services of the
 * Devices and Activities lots are on main: then those replace them.
 */
export interface SetupOverview {
  devices: number;
  commands: number;
  activityNames: ReadonlyMap<string, string>;
}

export async function getSetupOverview(http: Pick<HubHttpClient, 'get'>): Promise<SetupOverview> {
  const [inventory, activities] = await Promise.all([
    http.get<Inventory>('/api/inventory'),
    http.get<ActivitiesResponse>('/api/activities'),
  ]);
  return {
    devices: inventory.devices.length,
    commands: inventory.devices.reduce((sum, device) => sum + device.commands.length, 0),
    activityNames: new Map(activities.activities.map((activity) => [activity.id, activity.name])),
  };
}
