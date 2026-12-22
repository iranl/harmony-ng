import { commandIndex } from '../../../lib/services/devices';
import type { Device, RemoteKeyBinding } from '../../../lib/services/types';
import { commandsOf, keptValue } from './button-map';

/**
 * The presets of the button map (docs/UI_INVENTORY.md 11.3.15 and 11.3.16): each key takes the
 * first of its command names the device has, compared without case, spaces or punctuation. The
 * page shows the changes before it applies them. Off is not here: hub_rf ends the activity on that
 * key itself and never reads its binding.
 */
export type PresetKind = 'navigation' | 'numbers';

const NAVIGATION: Record<string, string[]> = {
  DirectionUp: ['up', 'directionup'],
  DirectionDown: ['down', 'directiondown'],
  DirectionLeft: ['left', 'directionleft'],
  DirectionRight: ['right', 'directionright'],
  Select: ['ok', 'select', 'enter'],
  Back: ['back', 'return', 'exit'],
  Exit: ['exit', 'cancel'],
  VolumeUp: ['volumeup', 'volup'],
  VolumeDown: ['volumedown', 'voldown'],
  VolumeMute: ['mute', 'volumemute'],
  ChannelUp: ['channelup', 'chup', 'pageup'],
  ChannelDown: ['channeldown', 'chdown', 'pagedown'],
  Rewind: ['rewind', 'rev'],
  Play: ['play', 'playpause'],
  FastForward: ['fastforward', 'forward', 'ffwd'],
  Pause: ['pause', 'playpause'],
  Stop: ['stop'],
  Record: ['record', 'rec'],
  Menu: ['menu', 'topmenu', 'homemenu'],
  Info: ['info', 'display', 'guide'],
  Guide: ['guide', 'epg'],
  Red: ['red', 'colorred', 'buttonred'],
  Green: ['green', 'colorgreen', 'buttongreen'],
  Yellow: ['yellow', 'coloryellow', 'buttonyellow'],
  Blue: ['blue', 'colorblue', 'buttonblue'],
};

/**
 * "5", "Number5", "Num5", "Digit5"; the stock remote's number pad takes "-", ".", "*" or
 * NumberPlus for the dash key and Enter, NumberEnter, "#" or ENT for Enter, the names a migrated
 * stock configuration has.
 */
const NUMBERS: Record<string, string[]> = {
  ...Object.fromEntries(
    Array.from({ length: 10 }, (_, n) => [
      `Number${n}`,
      [`${n}`, `number${n}`, `num${n}`, `digit${n}`],
    ]),
  ),
  NumberEnter: ['numberenter', 'enter', 'ent', '#', 'ok'],
  NumberPlus: ['-', '.', '*', 'numberplus', 'dash', 'minus', 'hyphen', 'plusminus'],
};

const ALIASES: Record<PresetKind, Record<string, string[]>> = {
  navigation: NAVIGATION,
  numbers: NUMBERS,
};

/** A name made of punctuation only ("-", "#") is kept as it is, trimmed. */
function normalized(name: string): string {
  const text = name.trim().toLowerCase();
  return text.replace(/[^a-z0-9]/g, '') || text;
}

/** One key the preset binds: the command, and the key's own binding it replaces. */
export interface PresetChange {
  key: string;
  command: string;
  replaces: RemoteKeyBinding | null;
}

/** What the preset binds with the device's commands, in key order; `own` is the scope's map. */
export function presetChanges(
  kind: PresetKind,
  device: Device | null,
  own: Readonly<Record<string, RemoteKeyBinding | undefined>>,
): PresetChange[] {
  const names = commandsOf(device).map((command) => command.name);
  return Object.entries(ALIASES[kind]).flatMap(([key, aliases]) => {
    for (const alias of aliases) {
      const command = names.find((name) => normalized(name) === alias);
      if (command) return [{ key, command, replaces: own[key] ?? null }];
    }
    return [];
  });
}

/**
 * The binding a preset gives a key: the change's command, by name (the first of that name). A key
 * whose own binding already names that device and command keeps its fixed value (docs/API.md
 * 12.4), as the editor and the legacy auto-map do; on a combined device only when it names the
 * same one of a repeated name (commandIndex). Another command drops it.
 */
export function presetBinding(
  device: Device | null,
  deviceId: string,
  { command, replaces }: Pick<PresetChange, 'command' | 'replaces'>,
): RemoteKeyBinding {
  const commands = commandsOf(device);
  const at = commandIndex(commands, { command });
  const same = at >= 0 && replaces !== null && commandIndex(commands, replaces) === at;
  return {
    type: 'command',
    action: 'device_cmd',
    deviceId,
    command,
    ...(same ? keptValue(replaces, deviceId, command) : {}),
  };
}

/** The device the number preset offers first: the first one with all ten digits. */
export function numbersDevice(devices: readonly Device[]): Device | undefined {
  return devices.find(
    (device) =>
      presetChanges('numbers', device, {}).filter((change) => /^Number\d$/.test(change.key))
        .length === 10,
  );
}
