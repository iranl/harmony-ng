import type { Device, RemoteKeyBinding, RemoteSlotMap } from '../../../lib/services/types';
import { commandsOf, deviceById, type MapContext } from './button-map';

/**
 * Where a key's binding comes from, in the order the Hub looks (payload/source/rf_keymap.c,
 * docs/API.md 7.6): the scope's own binding, the fallback entry of the activities ("Off / idle"),
 * the device's command named like the key, or the Hub itself for Off. Pure functions.
 */
export type BindingSource = 'here' | 'default' | 'name' | 'fixed' | 'none';

export interface ResolvedBinding {
  source: BindingSource;
  /** What the key does; null when it does nothing. */
  binding: RemoteKeyBinding | null;
}

/** The activities' "Off / idle" entry, which the editor's Off context shows. */
export const OFF_ID = '-1';

type Activities = RemoteSlotMap['activities'];
type Entry = Record<string, unknown>;

const isEntry = (value: unknown): value is Entry =>
  value !== null && typeof value === 'object' && !Array.isArray(value);

/** Whether a binding does something: not `none`, and an action, a command or a multi-press. */
export function isBound(binding: RemoteKeyBinding | null | undefined): boolean {
  if (!binding || binding.type === 'none' || binding.action === 'none') return false;
  return Boolean(
    binding.action ||
    binding.type ||
    binding.command ||
    binding.activityId ||
    binding.longPress ||
    binding.doublePress,
  );
}

/**
 * The key of the entry the Hub falls back to (fallback_activity_obj): `-1`, then `default`, then
 * the map's only non-empty activity; null when there is none.
 */
export function fallbackId(activities: Activities): string | null {
  if (OFF_ID in activities) return OFF_ID;
  if ('default' in activities) return 'default';
  const filled = Object.entries(activities).filter(
    ([, entry]) => isEntry(entry) && Object.keys(entry).length > 0,
  );
  return filled.length === 1 ? filled[0]![0] : null;
}

/** The fallback entry; a `-1` or `default` that is not an object ends the search with nothing. */
export function fallbackEntry(activities: Activities): Entry | null {
  const id = fallbackId(activities);
  const entry = id === null ? null : activities[id];
  return isEntry(entry) ? entry : null;
}

const explicitFallback = (id: string | null) => id === OFF_ID || id === 'default';

/**
 * The activities with their fallback written as `-1`: a copy of the only activity's keys (its
 * screen buttons stay its own), or an empty entry when there is no fallback. The Hub resolves
 * every key as before, and no later edit can make another activity the fallback.
 */
function withExplicitFallback(activities: Activities): Activities {
  const id = fallbackId(activities);
  if (explicitFallback(id)) return activities;
  const keys = id === null ? {} : { ...activities[id] };
  delete keys['screen_buttons'];
  return { ...activities, [OFF_ID]: JSON.parse(JSON.stringify(keys)) as Entry };
}

/**
 * Sets (or, with null, removes) a field of an activity's entry: a key's binding, or an option
 * such as `numpadDevice`. The Off context edits the fallback entry. When the edit would change
 * which entry is the fallback (an activity left empty, a second one filled, Off bound in a map
 * without `-1`), the fallback is first made explicit, so the keys of the other activities keep
 * resolving as they did.
 */
export function withActivityKey(
  map: RemoteSlotMap,
  activityId: string,
  key: string,
  value: unknown,
): RemoteSlotMap {
  const edit = (activities: Activities): Activities => {
    const id = fallbackId(activities);
    const target = activityId === OFF_ID && explicitFallback(id) ? id! : activityId;
    const entry: Entry = { ...activities[target] };
    if (value === null) delete entry[key];
    else entry[key] = value;
    const next = { ...activities, [target]: entry };
    if (Object.keys(entry).length === 0 && !explicitFallback(target)) delete next[target];
    return next;
  };
  const before = fallbackId(map.activities);
  let activities = edit(map.activities);
  if (fallbackId(activities) !== before) activities = edit(withExplicitFallback(map.activities));
  return { ...map, activities };
}

/**
 * The map with the key bound to `draft` in the page's context, or unbound when the draft binds
 * nothing. A layer keeps an empty entry: it still exists, and binds nothing.
 */
export function withBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  draft: RemoteKeyBinding,
): RemoteSlotMap {
  const acts = Boolean(
    draft.action || draft.type || draft.command || draft.longPress || draft.doublePress,
  );
  const binding = acts ? draft : null;
  if (at.scope === 'activity') return withActivityKey(map, at.activityId, key, binding);
  const section = at.scope === 'device' ? 'devices' : 'layers';
  const owner = at.scope === 'device' ? at.deviceId : at.layer;
  const entries = { ...map[section] };
  const entry = { ...entries[owner] };
  if (binding) entry[key] = binding;
  else delete entry[key];
  entries[owner] = entry;
  if (section === 'devices' && Object.keys(entry).length === 0) delete entries[owner];
  return { ...map, [section]: entries };
}

const NUMBER_KEY = /^Number(\d|Plus|Enter)$/;
const NUMBER_ALIASES: Record<string, string[]> = {
  NumberPlus: ['-', '.', 'dash'],
  NumberEnter: ['enter', 'ent', '#'],
};

/** The device's command the Hub sends for a key nothing binds: same name, or a number alias. */
export function sameNameCommand(device: Device | null, key: string): string | null {
  const names = [key.toLowerCase()];
  const digit = /^Number(\d)$/.exec(key)?.[1];
  if (digit !== undefined) names.push(digit);
  names.push(...(NUMBER_ALIASES[key] ?? []));
  const commands = commandsOf(device);
  for (const name of names) {
    const found = commands.find((command) => command.name.toLowerCase() === name);
    if (found) return found.name;
  }
  return null;
}

/** A device's page binding of the key, or its command named like the key. */
function fromDevice(map: RemoteSlotMap, devices: readonly Device[], deviceId: string, key: string) {
  const own = map.devices?.[deviceId]?.[key];
  if (isEntry(own)) return { source: 'here' as const, binding: own };
  const command = sameNameCommand(deviceById(devices, deviceId), key);
  return command
    ? { source: 'name' as const, binding: { action: 'device_cmd', deviceId, command } }
    : { source: 'none' as const, binding: null };
}

/**
 * A number key's device: the `numpadDevice` of the activity's own entry, or of the fallback
 * entry when the activity has none, unless that entry turns the number pad off.
 */
function numpadDeviceOf(activities: Activities, activityId: string): string | null {
  const own = activities[activityId];
  const entry = isEntry(own) ? own : fallbackEntry(activities);
  if (!entry || entry['numpadDisabled']) return null;
  const device = entry['numpadDevice'];
  return typeof device === 'string' && device ? device : null;
}

/** What a key does in the page's context, and where that comes from. */
export function resolveBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  devices: readonly Device[],
): ResolvedBinding {
  if (at.scope === 'layer') {
    const own = at.layer ? map.layers?.[at.layer]?.[key] : undefined;
    return isEntry(own) ? { source: 'here', binding: own } : { source: 'none', binding: null };
  }
  // hub_rf ends the activity on Off before it reads any map.
  if (key === 'PowerOffActivity') return { source: 'fixed', binding: null };
  if (at.scope === 'device') return fromDevice(map, devices, at.deviceId, key);

  const activities = map.activities;
  if (at.activityId !== OFF_ID) {
    const entry = activities[at.activityId];
    if (isEntry(entry) && Object.hasOwn(entry, key)) {
      const own = entry[key];
      // A binding that is not an object (null in a hand-edited map) ends the search.
      return isEntry(own) ? { source: 'here', binding: own } : { source: 'none', binding: null };
    }
  }
  const numpadDevice = NUMBER_KEY.test(key) ? numpadDeviceOf(activities, at.activityId) : null;
  if (numpadDevice && deviceById(devices, numpadDevice)) {
    const found = fromDevice(map, devices, numpadDevice, key);
    if (found.binding) return { ...found, source: 'name' };
  }
  const fallback = fallbackEntry(activities)?.[key];
  if (!isEntry(fallback)) return { source: 'none', binding: null };
  const ownFallback = at.activityId === OFF_ID && explicitFallback(fallbackId(activities));
  return { source: ownFallback ? 'here' : 'default', binding: fallback };
}

/** The binding the activity would inherit with none of its own: what "Use the default" gives. */
export function inheritedBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  devices: readonly Device[],
): RemoteKeyBinding | null {
  if (at.scope !== 'activity' || at.activityId === OFF_ID) return null;
  const entry = { ...map.activities[at.activityId] };
  delete entry[key];
  const without = { ...map, activities: { ...map.activities, [at.activityId]: entry } };
  return resolveBinding(without, at, key, devices).binding;
}
