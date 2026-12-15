import type { Device, RemoteKeyBinding, RemoteSlotMap } from '../../../lib/services/types';
import { presetBinding, presetChanges } from '../../settings/remotes/presets';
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

/** What a key keeps of its binding when a role rebinds its press: its long and double press. */
const KEPT = ['longPress', 'doublePress', 'longPressMs', 'doublePressMs'] as const;

/**
 * The map with the activity's keys of each chosen role bound to that device, as the presets bind
 * them (a key already on that command keeps its fixed value). A key the device has no command for
 * keeps its binding; a rebound key keeps its long and double press. The map it was given is left as it was, and returned when no key changes.
 */
export function withRoles(
  map: RemoteSlotMap,
  activityId: string,
  choice: RoleChoice,
  devices: readonly Device[],
): RemoteSlotMap {
  const entry: Record<string, unknown> = { ...map.activities[activityId] };
  let bound = 0;
  for (const role of CONTROL_ROLES) {
    const device = deviceOf(devices, choice[role]);
    if (!device) continue;
    for (const { key, command } of roleKeys(role, device)) {
      const old = (entry[key] ?? null) as RemoteKeyBinding | null;
      const kept = Object.fromEntries(
        KEPT.flatMap((field) => (old?.[field] ? [[field, old[field]]] : [])),
      );
      const binding = presetBinding(device, String(device.id), { command, replaces: old });
      entry[key] = { ...binding, ...kept };
      bound += 1;
    }
  }
  if (bound === 0) return map;
  return { ...map, activities: { ...map.activities, [activityId]: entry } };
}

/** The devices the activity's own bindings of the role's keys send to, in key order. */
export function roleDevices(map: RemoteSlotMap, activityId: string, role: ControlRole): string[] {
  const entry = map.activities[activityId] ?? {};
  const ids = ROLE_KEYS[role].flatMap((key) => {
    const binding = entry[key] as RemoteKeyBinding | undefined;
    const id = binding?.deviceId ?? binding?.targetDevice;
    return id === undefined ? [] : [String(id)];
  });
  return [...new Set(ids)];
}
