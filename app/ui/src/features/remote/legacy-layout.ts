import { commandOf } from '../../lib/services/devices';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import { bindRanked, commandNamed, rankDevices, type KeyBinding, type KeyRole } from './keys';

type Field = 'type' | 'name' | 'model';

// The legacy engine's `classifyDevices` (engine_base.js), word for word: each word counts in its
// own field only, so a device named "Streaming Box" is no source there.
const KINDS: Record<'display' | 'audio' | 'source', Record<Field, readonly string[]>> = {
  display: {
    type: ['tv', 'television', 'projector', 'display'],
    name: ['tv', 'television', 'projector', 'samsung', 'lg', 'sony'],
    model: ['tv', 'oled'],
  },
  audio: {
    type: ['receiver', 'stereo', 'soundbar', 'audio', 'amplifier', 'avr'],
    name: ['denon', 'receiver', 'soundbar', 'yamaha', 'sonos', 'marantz', 'onkyo', 'bose', 'avr'],
    model: ['avr'],
  },
  source: {
    type: [
      'streaming',
      'game',
      'cable',
      'satellite',
      'settop',
      'media',
      'dvd',
      'bluray',
      'cd',
      'tuner',
    ],
    name: [
      'apple',
      'roku',
      'shield',
      'fire',
      'chromecast',
      'kodi',
      'playstation',
      'xbox',
      'nintendo',
      'tivo',
      'bluray',
    ],
    model: ['apple', 'roku'],
  },
};

function isKind(words: Record<Field, readonly string[]>, device: Device): boolean {
  return (Object.keys(words) as Field[]).some((field) => {
    const text = String(device[field] ?? '').toLowerCase();
    return words[field].some((word) => text.includes(word));
  });
}

/** Where `generateDefaultLayout` puts each key in the 5 by 8 grid: slot, caption, variant. */
const CELLS: readonly (readonly [number, KeyRole, string, string?])[] = [
  [0, 'power', 'PWR', 'danger'],
  [1, 'input', 'INPUT'],
  [2, 'home', 'HOME'],
  [3, 'guide', 'GUIDE'],
  [4, 'info', 'INFO'],
  [5, 'menu', 'MENU'],
  [6, 'back', 'BACK'],
  [7, 'up', '▲'],
  [8, 'exit', 'EXIT'],
  [10, 'volumeUp', 'VOL +'],
  [11, 'left', '◀'],
  [12, 'select', 'OK', 'primary'],
  [13, 'right', '▶'],
  [14, 'channelUp', 'CH +'],
  [15, 'volumeDown', 'VOL -'],
  [16, 'replay', 'REPLAY'],
  [17, 'down', '▼'],
  [18, 'skip', 'SKIP'],
  [19, 'channelDown', 'CH -'],
  [20, 'mute', 'MUTE', 'warning'],
  [21, 'audio', 'AUDIO'],
  [22, 'options', 'OPT'],
  [23, 'subtitles', 'SUB'],
  [24, 'previousChannel', 'PREV'],
  [25, 'rewind', 'REW'],
  [26, 'play', 'PLAY', 'accent'],
  [27, 'pause', 'PAUSE'],
  [28, 'stop', 'STOP'],
  [29, 'fastForward', 'FF'],
  [30, 'record', 'REC', 'danger'],
  [34, 'dvr', 'DVR'],
  [35, 'red', 'RED', 'danger'],
  [36, 'green', 'GREEN', 'accent'],
  [37, 'yellow', 'YELLOW', 'warning'],
  [38, 'blue', 'BLUE', 'primary'],
];

const POWER_OFF = ['poweroff', 'systempoweroff', 'off'];

/**
 * The default grid the legacy remote makes for an activity from these devices
 * (engine_base.js `generateDefaultLayout`, activity scope): the keys bound with its own
 * classification, in its slots and captions, and Off in Info's slot when a display device has
 * one. Only to recognise a saved grid that is still that default.
 */
export function legacyDefaultGrid(hubDevices: readonly Device[]): (LayoutButton | null)[] {
  // The legacy UI hands the engine each device's commands sorted by name
  // (app_activities_state.js): of two spellings of one key, `Volume+` and `VolumeUp`, it binds
  // the first in that order.
  const devices = hubDevices.map((device) => ({
    ...device,
    commands: device.commands
      .map(commandOf)
      .sort((a, b) => a.name.toLowerCase().localeCompare(b.name.toLowerCase())),
  }));
  const of = (kind: keyof typeof KINDS) => devices.filter((device) => isKind(KINDS[kind], device));
  const ranked = rankDevices(devices, {
    display: of('display'),
    audio: of('audio'),
    source: of('source'),
  });
  const bindings = bindRanked(ranked);
  const grid: (LayoutButton | null)[] = Array(40).fill(null);
  const place = (slot: number, { device, command }: KeyBinding, label: string, variant = '') => {
    grid[slot] = { deviceId: device.id, command: command.name, label, variant };
  };
  for (const [slot, role, label, variant] of CELLS) {
    const binding = bindings[role];
    if (binding) place(slot, binding, label, variant);
  }
  const [off] = ranked.display.flatMap((device) => {
    const command = POWER_OFF.map((name) => commandNamed(device, name)).find(Boolean);
    return command ? [{ device, command }] : [];
  });
  if (off) place(4, off, 'OFF', 'danger');
  return grid;
}

/**
 * Whether a saved grid is still the default an older legacy remote made for an activity from the
 * commands of every device, and saved on its first visit: compared cell by cell, as
 * engine_base.js `isOldActivityDefault` does, by device, command, caption and variant (and command
 * id, which that default never sets). Never edited, it is the default again.
 */
export function isOldActivityDefault(
  grid: readonly (LayoutButton | null)[],
  devices: readonly Device[],
): boolean {
  const old = legacyDefaultGrid(devices);
  const cell = (button: LayoutButton | null | undefined) =>
    button?.command
      ? [
          button.deviceId,
          button.command,
          button.label,
          button.variant ?? '',
          button.commandId ?? '',
        ].join('\n')
      : '';
  return (
    grid.length === old.length && grid.every((button, slot) => cell(button) === cell(old[slot]))
  );
}
