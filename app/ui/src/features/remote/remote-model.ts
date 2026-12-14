import type { Activity, Device } from '../../lib/services/types';

/** Display Order, lowest first; equal orders keep their place (docs/API.md 4.1). */
export function sortedActivities(activities: readonly Activity[]): Activity[] {
  return activities
    .map((activity, index) => ({ activity, index }))
    .sort((a, b) => (a.activity.order ?? 99) - (b.activity.order ?? 99) || a.index - b.index)
    .map(({ activity }) => activity);
}

/** The activity's devices in its own order, without those hidden on the remote. */
export function activityDevices(activity: Activity, devices: readonly Device[]): Device[] {
  const byId = new Map(devices.map((device) => [device.id, device]));
  const result: Device[] = [];
  for (const id of activity.deviceIds ?? []) {
    const device = byId.get(id);
    if (device && !device.hideOnRemote && !result.includes(device)) result.push(device);
  }
  return result;
}

/** Command names of a device, once each; entries are objects or, on old files, names. */
export function commandNames(device: Device): string[] {
  const names: string[] = [];
  for (const command of device.commands ?? []) {
    const name = typeof command === 'string' ? command : command?.name;
    if (typeof name === 'string' && name.length > 0 && !names.includes(name)) names.push(name);
  }
  return names;
}
