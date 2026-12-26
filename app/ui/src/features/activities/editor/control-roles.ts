import { commandIndex, commandSlot } from '../../../lib/services/devices';
import type {
  Device,
  DeviceCommand,
  RemoteKeyBinding,
  RemoteSlotMap,
} from '../../../lib/services/types';
import type { KeyBinding } from '../../remote/keys';
import {
  explicitFallback,
  fallbackId,
  hasOwnPress,
  resolveBinding,
  withActivityKey,
} from '../../settings/remotes/binding-source';
import { commandsOf, copyOf, type MapContext } from '../../settings/remotes/button-map';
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
  channels: ['ChannelUp', 'ChannelDown', 'Red', 'Green', 'Yellow', 'Blue'],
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

/** The colour keys go with the channels but do not decide who changes them. */
const COLOUR_KEYS: readonly string[] = ['Red', 'Green', 'Yellow', 'Blue'];

/**
 * The device proposed for each role among the activity's: the one with a command for most of
 * the role's keys, the colour keys left out. A tie goes to a source before a TV (whose picture
 * shows the others), then to the one with more colour keys, then to the power-on order. A role
 * none of them can take is left as it is.
 */
export function proposeRoles(devices: readonly Device[]): RoleChoice {
  const choice = keepRoles();
  for (const role of CONTROL_ROLES) {
    const ranked = devices
      .map((device, order) => {
        const keys = roleKeys(role, device);
        const colours = keys.filter(({ key }) => COLOUR_KEYS.includes(key)).length;
        return { device, order, count: keys.length - colours, colours };
      })
      .filter(({ count, colours }) => count + colours > 0)
      .sort(
        (a, b) =>
          b.count - a.count ||
          Number(isDisplay(a.device)) - Number(isDisplay(b.device)) ||
          b.colours - a.colours ||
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

/** The map's context of an activity's own keys. */
export const activityAt = (activityId: string): MapContext => ({
  scope: 'activity',
  activityId,
  deviceId: '',
  layer: '',
});

const isEntry = (value: unknown): value is RemoteKeyBinding =>
  value !== null && typeof value === 'object' && !Array.isArray(value);

/** Whether a binding's press sends a device command (docs/API.md 7.6). */
export function sendsCommand(binding: RemoteKeyBinding): boolean {
  const action = binding.action ?? binding.type;
  return action === undefined
    ? typeof binding.command === 'string'
    : action === 'device_cmd' || action === 'command';
}

/**
 * Whether a role may bind the key. One the activity binds by hand to something else than a
 * device command (a layer, a script, nothing at all with `{}` or `none`) stays as it is; a key
 * with only a long or double press gets its press. A key the activity does not bind keeps an
 * action it gets from the fallback entry (a layer for every activity), and takes the role over
 * a command or over nothing.
 */
function rebindable(old: unknown, current: RemoteKeyBinding | null): boolean {
  if (old === undefined) {
    if (!current || !hasOwnPress(current)) return true;
    const action = current.action ?? current.type;
    return sendsCommand(current) || action === 'none';
  }
  if (!isEntry(old)) return false;
  if (hasOwnPress(old)) return sendsCommand(old);
  return isEntry(old.longPress) || isEntry(old.doublePress);
}

/**
 * What the key does now (`current`) and the binding a new press takes over (`prev`): its own, or
 * the fallback entry's when `inherits`. hub_rf reads one entry per key: an own binding hides the
 * fallback's multi-press and confirm, so it takes them along. Null when the key is not
 * {@link rebindable}.
 */
function pressToRebind(
  map: RemoteSlotMap,
  activityId: string,
  key: string,
  devices: readonly Device[],
  inherits: boolean,
): { current: RemoteKeyBinding | null; prev: RemoteKeyBinding | null } | null {
  const old = map.activities[activityId]?.[key];
  const { source, binding: current } = resolveBinding(map, activityAt(activityId), key, devices);
  if (!rebindable(old, current)) return null;
  const inherited = inherits && old === undefined && source === 'default';
  return { current, prev: isEntry(old) ? old : inherited ? current : null };
}

/** A key's press sending the command, with the multi-press and confirm of `prev`. */
function commandPress(
  prev: RemoteKeyBinding | null,
  { device, command, value }: { device: Device; command: DeviceCommand; value?: number | string },
): RemoteKeyBinding {
  const kept = Object.fromEntries(
    KEPT.flatMap((field) => (prev?.[field] !== undefined ? [[field, copyOf(prev[field])]] : [])),
  );
  return {
    type: 'command',
    action: 'device_cmd',
    deviceId: String(device.id),
    command: command.name,
    ...commandSlot(command),
    ...(value !== undefined && { value }),
    ...kept,
  };
}

/**
 * The map with the activity's key sending the command and its fixed value; null when the key is
 * bound to something else than a device command, and stays as it is. It keeps its multi-press and
 * confirm, those it got from any fallback entry too. `devices` is every device of the Hub.
 */
export function withKeyCommand(
  map: RemoteSlotMap,
  activityId: string,
  key: string,
  binding: KeyBinding,
  devices: readonly Device[],
): RemoteSlotMap | null {
  const press = pressToRebind(map, activityId, key, devices, true);
  return press && withActivityKey(map, activityId, key, commandPress(press.prev, binding));
}

/**
 * The key bound to the device's command named `command`, with its reference (one name can be on
 * two transports, docs/API.md 3.10); null when what the key sends now (`current`, its own
 * binding or the one the Hub falls back to) is already a command of that name to the device,
 * whatever its transport, and the key is left as it is, its fixed value (docs/API.md 12.4)
 * with it. A rebound key sends another command: no value goes with it. It keeps the multi-press
 * and confirm of `prev`, the binding it had.
 */
function roleBinding(
  prev: RemoteKeyBinding | null,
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
  return commandPress(prev, { device, command: target });
}

/**
 * The map with the activity's keys of each chosen role bound to that device, picked among the
 * activity's `devices`. A key the device has no command for, one that already sends that
 * command, and one bound by hand to something else than a device command keep their binding; a
 * rebound key keeps its multi-press and confirm, also those it got from the `-1` or `default`
 * entry. What a key sends now is resolved with every
 * device the Hub `knows`, as hub_rf does (a number pad device outside the activity). The
 * fallback entry stays the one the Hub reads (withActivityKey()). The map it was given is left as
 * it was, and returned when no key changes.
 */
export function withRoles(
  map: RemoteSlotMap,
  activityId: string,
  choice: RoleChoice,
  devices: readonly Device[],
  knows: readonly Device[] = devices,
): RemoteSlotMap {
  let next = map;
  // Judged on the map as given: a first write may copy the only other activity into `-1`, whose
  // multi-press and confirm stay its own.
  const shared = explicitFallback(fallbackId(map.activities));
  for (const role of CONTROL_ROLES) {
    const device = deviceOf(devices, choice[role]);
    if (!device) continue;
    for (const { key, command } of roleKeys(role, device)) {
      const press = pressToRebind(next, activityId, key, knows, shared);
      const binding = press && roleBinding(press.prev, press.current, device, command);
      if (binding) next = withActivityKey(next, activityId, key, binding);
    }
  }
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
