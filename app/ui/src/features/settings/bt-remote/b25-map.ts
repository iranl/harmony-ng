import { commandIndex, commandOf, commandSlot } from '../../../lib/services/devices';
import type { BtKeyBinding, BtRemoteMap, Device, DeviceCommand } from '../../../lib/services/types';
import { fixedValue, keptValue } from '../remotes/button-map';

/** The map's entry for no activity running: every activity falls back to it (bt_remote.c). */
export const DEFAULT_CONTEXT = '-1';

/** What a key does; `other` is an action this app does not edit (`passthrough_bt`). */
export type BindingKind = 'unmapped' | 'device_cmd' | 'activity_start' | 'activity_stop' | 'other';

/** The key's binding in that context, as the Hub stores it. */
export function bindingOf(
  map: BtRemoteMap,
  context: string,
  key: string,
): BtKeyBinding | undefined {
  return map.activities?.[context]?.[key];
}

/** The action `hub_btstack` reads: `action`, else the older `type`. */
export function bindingKind(binding: BtKeyBinding | undefined): BindingKind {
  if (!binding) return 'unmapped';
  const action = binding.action ?? binding.type;
  return action === 'device_cmd' || action === 'activity_start' || action === 'activity_stop'
    ? action
    : 'other';
}

/** The device or activity a binding names, under its current or its older field. */
export const bindingDevice = (binding: BtKeyBinding | undefined) =>
  binding?.deviceId ?? binding?.targetDevice;
export const bindingActivity = (binding: BtKeyBinding | undefined) =>
  binding?.activityId ?? binding?.targetActivity;

export type KeyState = 'mapped' | 'inherited' | 'unmapped';

/** A key unmapped in an activity does what it does with no activity running. */
export function keyState(map: BtRemoteMap, context: string, key: string): KeyState {
  if (bindingOf(map, context, key)) return 'mapped';
  if (context !== DEFAULT_CONTEXT && bindingOf(map, DEFAULT_CONTEXT, key)) return 'inherited';
  return 'unmapped';
}

/**
 * A key sending one of the device's commands. A command that names its transport also gives its
 * slot, which picks one of a combined device's same-named commands (3.10), as sendDeviceCommand.
 */
export function deviceBinding(deviceId: string, command: DeviceCommand): BtKeyBinding {
  const named = typeof command.transport === 'string' && command.transport !== '';
  return {
    action: 'device_cmd',
    deviceId,
    command: command.name,
    ...(named && commandSlot(command)),
  };
}

/** The command of the device a binding names (commandIndex). */
export const boundCommand = (device: Device, binding: BtKeyBinding): number =>
  commandIndex(device.commands.map(commandOf), binding);

/**
 * The key bound to the device's command at `index`, over `prev`, the key's binding it replaces.
 * A binding that still names the same device and command keeps its fixed value (docs/API.md
 * 12.4), as the button map's editor: on a combined device the same one of a repeated name
 * (commandIndex). Another command drops it (it was that command's value). With `edit`, the key
 * sheet's value field: a Home Assistant slider or select takes the value it shows.
 */
export function keyBinding(
  device: Device,
  index: number,
  prev: BtKeyBinding | null | undefined,
  edit?: { text: string; devices: readonly Device[] },
): BtKeyBinding {
  const command = commandOf(device.commands[index]);
  const binding = deviceBinding(device.id, command);
  const same = prev && boundCommand(device, prev) === index ? prev : null;
  return {
    ...binding,
    ...(edit
      ? fixedValue(
          edit.devices,
          { ...binding, command: command.name, deviceId: device.id },
          same,
          edit.text,
        )
      : keptValue(same, device.id, command.name)),
  };
}

/** The map with that key bound, or unbound for `null`; the map given is not changed. */
export function withBinding(
  map: BtRemoteMap,
  context: string,
  key: string,
  binding: BtKeyBinding | null,
): BtRemoteMap {
  const keys = { ...map.activities?.[context] };
  if (binding) keys[key] = binding;
  else delete keys[key];
  return { ...map, activities: { ...map.activities, [context]: keys } };
}

/** The map without the remote's address, as the Hub keeps it after an unpair; its name stays. */
export function withoutAddress(map: BtRemoteMap): BtRemoteMap {
  if (!map.remote) return map;
  const remote = { ...map.remote };
  delete remote.bdaddr;
  return { ...map, remote };
}

/** Every key of every context unbound, the remote's name and address kept. */
export function withoutBindings(map: BtRemoteMap): BtRemoteMap {
  return { ...map, activities: {} };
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
        keyBinding(device, index, bindingOf(next, context, key)),
      );
      count += 1;
    }
  }
  return { map: next, count };
}
