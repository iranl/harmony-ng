import { commandIndex, commandOf, commandSlot } from '../../../lib/services/devices';
import type { BtKeyBinding, BtRemoteMap, Device, DeviceCommand } from '../../../lib/services/types';
import { fixedValue, keptValue, NOTHING } from '../remotes/button-map';
import { genericNames, reportedName } from './consumer-keys';

/** The map's entry for no activity running: every activity falls back to it (bt_remote.c). */
export const DEFAULT_CONTEXT = '-1';

/** Whose keys a context names: an activity's, or a key layer's (docs/API.md 6.7). */
export type MapSection = 'activities' | 'layers';

const EDITED_KINDS = ['device_cmd', 'activity_start', 'activity_stop', 'layer_toggle'] as const;

/**
 * What a key does: `none` is a key bound to nothing, which takes no other entry's binding either;
 * `other` is an action this app does not edit (`passthrough_bt`).
 */
export type BindingKind = 'unmapped' | 'none' | 'other' | (typeof EDITED_KINDS)[number];

/**
 * The key's binding in that context, as the Hub stores it; `null` in a layer is nothing. Without
 * one under the key's own name, one saved under a generic name of it counts, as on the Hub.
 */
export function bindingOf(
  map: BtRemoteMap,
  context: string,
  key: string,
  section: MapSection = 'activities',
): BtKeyBinding | undefined {
  const keys = map[section]?.[context];
  const name = [key, ...genericNames(key)].find((each) => keys && each in keys) ?? key;
  const binding = keys?.[name];
  return binding === null && section === 'layers' ? { ...NOTHING } : (binding ?? undefined);
}

/** Resolve aliases within each activity before checking toggles and activity fallback. */
export function resolvedActivities(map: BtRemoteMap) {
  return Object.fromEntries(
    Object.entries(map.activities ?? {}).map(([id, keys]) => {
      const names = new Set(Object.keys(keys ?? {}).map(reportedName));
      return [id, Object.fromEntries([...names].map((key) => [key, bindingOf(map, id, key)]))];
    }),
  );
}

/** The action `hub_btstack` reads: `action`, else the older `type`. */
export function bindingKind(binding: BtKeyBinding | undefined): BindingKind {
  if (!binding) return 'unmapped';
  const action = binding.action ?? binding.type ?? 'none';
  if (action === 'none') return 'none';
  return EDITED_KINDS.find((kind) => kind === action) ?? 'other';
}

/** The device or activity a binding names, under its current or its older field. */
export const bindingDevice = (binding: BtKeyBinding | undefined) =>
  binding?.deviceId ?? binding?.targetDevice;
export const bindingActivity = (binding: BtKeyBinding | undefined) =>
  binding?.activityId ?? binding?.targetActivity;

/** `activity`: a key its layer leaves to the running activity. */
export type KeyState = 'mapped' | 'inherited' | 'activity' | 'unmapped';

/** A key unmapped in an activity does what it does with no activity running. */
export function keyState(
  map: BtRemoteMap,
  context: string,
  key: string,
  section: MapSection = 'activities',
): KeyState {
  if (bindingOf(map, context, key, section)) return 'mapped';
  if (section === 'layers') return 'activity';
  if (context !== DEFAULT_CONTEXT && bindingOf(map, DEFAULT_CONTEXT, key)) return 'inherited';
  return 'unmapped';
}

/**
 * One of the device's commands. A command that names its transport also gives its slot, which
 * picks one of a combined device's same-named commands (3.10), as sendDeviceCommand.
 */
function commandRef(deviceId: string, command: DeviceCommand): BtKeyBinding {
  const named = typeof command.transport === 'string' && command.transport !== '';
  return { deviceId, command: command.name, ...(named && commandSlot(command)) };
}

/** A key sending one of the device's commands. */
export function deviceBinding(deviceId: string, command: DeviceCommand): BtKeyBinding {
  return { action: 'device_cmd', ...commandRef(deviceId, command) };
}

/** The command of the device a binding names (commandIndex). */
export const boundCommand = (device: Device, binding: BtKeyBinding): number =>
  commandIndex(device.commands.map(commandOf), binding);

/**
 * The device's command at `index`, over `prev`, the one it replaces. One that still names the same
 * device and command keeps its fixed value (docs/API.md 12.4), as the button map's editor: on a
 * combined device the same one of a repeated name (commandIndex). Another command drops it (it was
 * that command's value). Without an `action`, as a `layer_toggle` names what it sends. With
 * `edit`, the key sheet's value field: a Home Assistant slider or select takes the value it shows.
 */
export function sentCommand(
  device: Device,
  index: number,
  prev: BtKeyBinding | null | undefined,
  edit?: { text: string; devices: readonly Device[] },
): BtKeyBinding {
  const command = commandOf(device.commands[index]);
  const ref = commandRef(device.id, command);
  const same = prev && boundCommand(device, prev) === index ? prev : null;
  return {
    ...ref,
    ...(edit
      ? fixedValue(
          edit.devices,
          { ...ref, command: command.name, deviceId: device.id },
          same,
          edit.text,
        )
      : keptValue(same, device.id, command.name)),
  };
}

/** The key bound to that command. */
export function keyBinding(
  device: Device,
  index: number,
  prev: BtKeyBinding | null | undefined,
  edit?: { text: string; devices: readonly Device[] },
): BtKeyBinding {
  return { action: 'device_cmd', ...sentCommand(device, index, prev, edit) };
}

/**
 * The map with that key bound, or unbound for `null`; the map given is not changed. The key's
 * generic names go, so that an old binding under one does not come back.
 */
export function withBinding(
  map: BtRemoteMap,
  context: string,
  key: string,
  binding: BtKeyBinding | null,
  section: MapSection = 'activities',
): BtRemoteMap {
  const keys: Record<string, BtKeyBinding | null> = { ...map[section]?.[context] };
  for (const name of genericNames(key)) delete keys[name];
  if (binding) keys[key] = binding;
  else delete keys[key];
  return { ...map, [section]: { ...map[section], [context]: keys } };
}

/** The map sharing the key layer of that RF slot, or keeping its own for `null`. */
export function withLayerSlot(map: BtRemoteMap, slot: number | null): BtRemoteMap {
  const next = { ...map };
  if (slot === null) delete next.layerSlot;
  else next.layerSlot = slot;
  return next;
}

/** The map without the remote's address, as the Hub keeps it after an unpair; its name stays. */
export function withoutAddress(map: BtRemoteMap): BtRemoteMap {
  if (!map.remote) return map;
  const remote = { ...map.remote };
  delete remote.bdaddr;
  return { ...map, remote };
}

/** Every key of every activity and layer unbound, the remote's name and address kept. */
export function withoutBindings(map: BtRemoteMap): BtRemoteMap {
  return { ...map, activities: {}, ...(map.layers && { layers: {} }) };
}

/**
 * Command names a key's auto-map looks for, best first, compared without case, spaces or signs.
 * They follow the names of the Harmony database and of the Bluetooth keyboard (`KEY_...`).
 */
const AUTO_MAP: Readonly<Record<string, readonly string[]>> = {
  power: ['powertoggle', 'power', 'poweroff', 'standby', 'keypower'],
  input: ['input', 'inputselect', 'source'],
  ...Object.fromEntries(
    Array.from({ length: 10 }, (_, digit) => [
      String(digit),
      [String(digit), `number${digit}`, `num${digit}`, `digit${digit}`, `key${digit}`],
    ]),
  ),
  guide: ['guide', 'epg'],
  info: ['info', 'information', 'display'],
  red: ['red'],
  green: ['green'],
  yellow: ['yellow'],
  blue: ['blue'],
  settings: ['settings', 'setup'],
  up: ['directionup', 'up', 'keyup'],
  down: ['directiondown', 'down', 'keydown'],
  left: ['directionleft', 'left', 'keyleft'],
  right: ['directionright', 'right', 'keyright'],
  select: ['select', 'ok', 'enter', 'keyenter'],
  back: ['back', 'return', 'exit', 'keyback', 'keyesc'],
  home: ['home', 'keyhome'],
  vol_up: ['volumeup', 'volup', 'keyvolumeup'],
  vol_down: ['volumedown', 'voldown', 'keyvolumedown'],
  mute: ['mute', 'keymute'],
  ch_up: ['channelup', 'chup', 'pageup'],
  ch_down: ['channeldown', 'chdown', 'pagedown'],
};

const normalise = (name: string) => name.toLowerCase().replace(/[^a-z0-9]/g, '');

/**
 * Binds every key the device has a command for in that context (docs/UI_INVENTORY.md 10.07). It
 * changes only the editor's copy, so the result can be reviewed before it is saved.
 */
export function autoMap(
  map: BtRemoteMap,
  context: string,
  device: Device,
  section: MapSection = 'activities',
): { map: BtRemoteMap; count: number } {
  const commands = device.commands.map(commandOf);
  let next = map;
  let count = 0;
  for (const [key, names] of Object.entries(AUTO_MAP)) {
    const index =
      names
        .map((name) => commands.findIndex((each) => normalise(each.name) === name))
        .find((each) => each >= 0) ?? -1;
    if (index >= 0) {
      // a key already bound to that command keeps its value (keyBinding)
      next = withBinding(
        next,
        context,
        key,
        keyBinding(device, index, bindingOf(next, context, key, section)),
        section,
      );
      count += 1;
    }
  }
  return { map: next, count };
}
