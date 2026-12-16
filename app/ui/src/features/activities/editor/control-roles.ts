import { commandIndex, commandSlot } from '../../../lib/services/devices';
import type { Device, RemoteKeyBinding, RemoteSlotMap } from '../../../lib/services/types';
import {
  hasOwnPress,
  resolveBinding,
  withActivityKey,
} from '../../settings/remotes/binding-source';
import { commandsOf, keptValue, type MapContext } from '../../settings/remotes/button-map';
import { presetChanges } from '../../settings/remotes/presets';
import { isDisplay } from '../draft';

/**
 * The control roles of an activity (docs/UI_DESIGN.md 7.4, the editor's Buttons step): which
 * device takes the volume, the navigation, the playback, the channels and the number keys of the
 * remotes. Each key takes the device's command found by the button map's presets
 * (docs/UI_INVENTORY.md 11.3.15, 11.3.16). Pure functions; the editor keeps the state.
 */

export const CONTROL_ROLES = ['volume', 'navigation', 'playback', 'channels', 'numbers'] as const;
export type ControlRole = (typeof CONTROL_ROLES)[number];

/** The keys of each role, as the remotes send them (docs/API.md 7.6). */
export const ROLE_KEYS: Readonly<Record<ControlRole, readonly string[]>> = {
  volume: ['VolumeUp', 'VolumeDown', 'VolumeMute'],
  navigation: [
    'DirectionUp',
    'DirectionDown',
    'DirectionLeft',
    'DirectionRight',
    'Select',
    'Back',
    'Exit',
    'Menu',
    'Info',
    'Guide',
  ],
  playback: ['Play', 'Pause', 'Stop', 'Rewind', 'FastForward', 'Record'],
  channels: ['ChannelUp', 'ChannelDown'],
  numbers: [
    ...Array.from({ length: 10 }, (_, digit) => `Number${digit}`),
    'NumberEnter',
    'NumberPlus',
  ],
};

/** The device chosen for each role, by id; empty leaves the role's keys as they are. */
export type RoleChoice = Record<ControlRole, string>;

export const keepRoles = (): RoleChoice => ({
  volume: '',
  navigation: '',
  playback: '',
  channels: '',
  numbers: '',
});

export interface RoleKey {
  key: string;
  command: string;
}

/** The keys of the role that `device` has a command for, with that command. */
export function roleKeys(role: ControlRole, device: Device | null): RoleKey[] {
  const changes = presetChanges(role === 'numbers' ? 'numbers' : 'navigation', device, {});
  return changes
    .filter((change) => ROLE_KEYS[role].includes(change.key))
    .map(({ key, command }) => ({ key, command }));
}

/**
 * The device proposed for each role among the activity's: the one with a command for most of
 * the role's keys. A tie goes to a source before a TV (whose picture shows the others), then to
 * the power-on order. A role none of them can take is left as it is.
 */
export function proposeRoles(devices: readonly Device[]): RoleChoice {
  const choice = keepRoles();
  for (const role of CONTROL_ROLES) {
    const ranked = devices
      .map((device, order) => ({ device, order, count: roleKeys(role, device).length }))
      .filter(({ count }) => count > 0)
      .sort(
        (a, b) =>
          b.count - a.count ||
          Number(isDisplay(a.device)) - Number(isDisplay(b.device)) ||
          a.order - b.order,
      );
    choice[role] = ranked[0] ? String(ranked[0].device.id) : '';
  }
  return choice;
}

const deviceOf = (devices: readonly Device[], id: string): Device | null =>
  id === '' ? null : (devices.find((device) => String(device.id) === id) ?? null);

/** How many keys the choice sets, of all the roles' keys: "29 of 33 set". */
export function roleCount(
  choice: RoleChoice,
  devices: readonly Device[],
): { set: number; total: number } {
  let set = 0;
  let total = 0;
  for (const role of CONTROL_ROLES) {
    set += roleKeys(role, deviceOf(devices, choice[role])).length;
    total += ROLE_KEYS[role].length;
  }
  return { set, total };
}

/** What a key keeps of its binding when a role rebinds its press: its multi-press and confirm. */
const KEPT = ['longPress', 'doublePress', 'longPressMs', 'doublePressMs', 'confirm'] as const;

const activityAt = (activityId: string): MapContext => ({
  scope: 'activity',
  activityId,
  deviceId: '',
  layer: '',
});

const isEntry = (value: unknown): value is RemoteKeyBinding =>
  value !== null && typeof value === 'object' && !Array.isArray(value);

/** Whether a binding's press sends a device command (docs/API.md 7.6). */
function sendsCommand(binding: RemoteKeyBinding): boolean {
  const action = binding.action ?? binding.type;
  return action === undefined
    ? typeof binding.command === 'string'
    : action === 'device_cmd' || action === 'command';
}

/**
 * Whether a role may bind the key: one bound by hand to something else than a device command
 * (a layer, a script, nothing at all with `{}` or `none`) stays as it is. A key with only a long
 * or double press gets its press.
 */
function rebindable(old: unknown): boolean {
  if (old === undefined) return true;
  if (!isEntry(old)) return false;
  if (hasOwnPress(old)) return sendsCommand(old);
  return isEntry(old.longPress) || isEntry(old.doublePress);
}

/**
 * The key bound to the device's command named `command`, with its reference (one name can be on
 * two transports, docs/API.md 3.10); null when what the key sends now (`current`, its own
 * binding or the one the Hub falls back to) is already a command of that name to the device,
 * whatever its transport, and the key is left as it is.
 */
function roleBinding(
  old: unknown,
  current: RemoteKeyBinding | null,
  device: Device,
  command: string,
): RemoteKeyBinding | null {
  const deviceId = String(device.id);
  const commands = commandsOf(device);
  const at = commandIndex(commands, { command });
  const target = commands[at];
  if (!target) return null;
  if (current && hasOwnPress(current) && sendsCommand(current)) {
    const sent = String(current.deviceId ?? current.targetDevice ?? '') === deviceId;
    if (sent && commands[commandIndex(commands, current)]?.name === target.name) return null;
  }
  const prev = isEntry(old) ? old : null;
  const kept = Object.fromEntries(
    KEPT.flatMap((field) => (prev?.[field] !== undefined ? [[field, prev[field]]] : [])),
  );
  return {
    type: 'command',
    action: 'device_cmd',
    deviceId,
    command: target.name,
    ...commandSlot(target),
    // A fixed value (docs/API.md 12.4) stays on the same command only.
    ...(prev && commandIndex(commands, prev) === at ? keptValue(prev, deviceId, target.name) : {}),
    ...kept,
  };
}

/**
 * The map with the activity's keys of each chosen role bound to that device. A key the device has
 * no command for, one that already sends that command, and one bound by hand to something else
 * than a device command keep their binding; a rebound key keeps its multi-press and confirm. The
 * fallback entry stays the one the Hub reads (withActivityKey()). The map it was given is left as
 * it was, and returned when no key changes.
 */
export function withRoles(
  map: RemoteSlotMap,
  activityId: string,
  choice: RoleChoice,
  devices: readonly Device[],
): RemoteSlotMap {
  let next = map;
  const at = activityAt(activityId);
  for (const role of CONTROL_ROLES) {
    const device = deviceOf(devices, choice[role]);
    if (!device) continue;
    for (const { key, command } of roleKeys(role, device)) {
      const old = next.activities[activityId]?.[key];
      if (!rebindable(old)) continue;
      const current = resolveBinding(next, at, key, devices).binding;
      const binding = roleBinding(old, current, device, command);
      if (binding) next = withActivityKey(next, activityId, key, binding);
    }
  }
  return next;
}

/** Top-level sections of a slot's map that are no activity (docs/API.md 7.6, is_map_section()). */
const MAP_SECTIONS = new Set(['activities', 'devices', 'layers', 'remote']);

/**
 * The map with its activities in an `activities` object. A map of the older layout keeps them at
 * the top level, which the Hub reads only while the map has no `activities` object (rf_keymap.c):
 * an `activities` object written beside them would hide them all. They are moved, unchanged; a
 * map of the current layout is returned as it is.
 */
export function withActivitiesSection(map: RemoteSlotMap): RemoteSlotMap {
  if (Object.keys(map.activities).length > 0) return map;
  const older = Object.entries(map).filter(
    ([key, value]) => !MAP_SECTIONS.has(key) && isEntry(value),
  );
  if (older.length === 0) return map;
  const activities = Object.fromEntries(older) as RemoteSlotMap['activities'];
  const next: RemoteSlotMap = { ...map, activities };
  for (const [key] of older) delete next[key];
  return next;
}

/**
 * The devices the role's keys send to while the activity runs, in key order, found as the Hub
 * finds them: the activity's own binding, the number pad device, the fallback entry, a command
 * named like the key (resolveBinding()).
 */
export function roleDevices(
  map: RemoteSlotMap,
  activityId: string,
  role: ControlRole,
  devices: readonly Device[],
): string[] {
  const at = activityAt(activityId);
  const ids = ROLE_KEYS[role].flatMap((key) => {
    const { binding } = resolveBinding(map, at, key, devices);
    const id =
      binding && sendsCommand(binding) ? (binding.deviceId ?? binding.targetDevice) : undefined;
    return id === undefined ? [] : [String(id)];
  });
  return [...new Set(ids)];
}
