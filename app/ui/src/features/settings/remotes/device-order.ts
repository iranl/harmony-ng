import type { Activity, Device, RemoteSlotMap } from '../../../lib/services/types';

/**
 * The order of the devices on a touch remote (docs/API.md 7.6, "deviceOrder" of a slot map): the
 * remote's device list, and each activity's devices on its card. A list names devices to put first;
 * the others follow in the default order (the Hub's device list, or the activity's `deviceIds`).
 * The Hub reads the lists the same way (rf_config_push.c), so a list never has to be complete:
 * an id it does not know or names twice is skipped. Pure functions; the page keeps the map.
 */

type Id = string | number;

/** The ids of a stored list as strings, without the entries that are no id. */
function idsOf(list: unknown): string[] {
  if (!Array.isArray(list)) return [];
  return list
    .filter((id): id is Id => (typeof id === 'string' && id !== '') || typeof id === 'number')
    .map((id) => (typeof id === 'number' ? String(Math.trunc(id)) : id));
}

/** `items` in `order`: the ones it names first, in its order, then the rest as they were. */
export function applyOrder<T>(items: readonly T[], order: unknown, idOf: (item: T) => string): T[] {
  const rest = [...items];
  const first: T[] = [];
  for (const id of idsOf(order)) {
    const at = rest.findIndex((item) => idOf(item) === id);
    if (at >= 0) first.push(...rest.splice(at, 1));
  }
  return [...first, ...rest];
}

/**
 * The devices a touch remote is pushed, in the Hub's order: not `hideOnRemote`, and no Home
 * Assistant device of an export (docs/API.md 12.3), as rf_config_push.c leaves them out.
 */
export function remoteDevices(devices: readonly Device[]): Device[] {
  return devices.filter((device) => {
    const ha = (device as { ha?: { key?: unknown } }).ha;
    return device.hideOnRemote !== true && !(device.type === 'HomeAssistant' && ha?.key);
  });
}

/** The remote's own order of its devices: the map's top-level `deviceOrder`, if any. */
export const slotDeviceOrder = (map: RemoteSlotMap): string[] => idsOf(map['deviceOrder']);

/** The activity's own order of its devices on the remote's card, if any. */
export const activityDeviceOrder = (map: RemoteSlotMap, activityId: string): string[] =>
  idsOf(map.activities?.[activityId]?.['deviceOrder']);

/** The devices of `devices` in the remote's order. */
export function devicesInSlotOrder(map: RemoteSlotMap, devices: readonly Device[]): Device[] {
  return applyOrder(devices, map['deviceOrder'], (device) => String(device.id));
}

/** The activity's device ids in the order its card shows them on this remote. */
export function activityDeviceIds(map: RemoteSlotMap, activity: Activity): string[] {
  const ids = (activity.deviceIds ?? []).map(String);
  return applyOrder(ids, map.activities?.[String(activity.id)]?.['deviceOrder'], (id) => id);
}

/** The activities with their devices in the order of their cards on this remote. */
export function activitiesInSlotOrder(
  map: RemoteSlotMap,
  activities: readonly Activity[],
): Activity[] {
  return activities.map((activity) =>
    activityDeviceOrder(map, String(activity.id)).length
      ? { ...activity, deviceIds: activityDeviceIds(map, activity) }
      : activity,
  );
}

/** The list with the entry at `index` moved by one place; unchanged past either end. */
export function movedId(ids: readonly string[], index: number, delta: -1 | 1): string[] {
  const to = index + delta;
  if (index < 0 || index >= ids.length || to < 0 || to >= ids.length) return [...ids];
  const next = [...ids];
  [next[index], next[to]] = [next[to]!, next[index]!];
  return next;
}

/**
 * The map with the remote's device order: `ids`, the whole list as shown, or null for the Hub's
 * order (the key goes).
 */
export function withSlotDeviceOrder(
  map: RemoteSlotMap,
  ids: readonly string[] | null,
): RemoteSlotMap {
  const next: RemoteSlotMap = { ...map };
  if (ids && ids.length) next['deviceOrder'] = [...ids];
  else delete next['deviceOrder'];
  return next;
}

/**
 * The map with an activity's device order on the remote: `ids`, or null for the order of its
 * `deviceIds` (the key goes, and an activity entry left empty by that goes too).
 */
export function withActivityDeviceOrder(
  map: RemoteSlotMap,
  activityId: string,
  ids: readonly string[] | null,
): RemoteSlotMap {
  const entry = { ...(map.activities?.[activityId] ?? {}) } as Record<string, unknown>;
  if (ids && ids.length) entry['deviceOrder'] = [...ids];
  else delete entry['deviceOrder'];
  const activities = { ...(map.activities ?? {}) };
  if (Object.keys(entry).length)
    activities[activityId] = entry as RemoteSlotMap['activities'][string];
  else delete activities[activityId];
  return { ...map, activities };
}
