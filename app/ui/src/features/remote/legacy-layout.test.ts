import { describe, expect, it } from 'vitest';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import { remoteDevicesFixture, tv } from '../../test/fixtures/remote';
import { isOldActivityDefault, legacyDefaultGrid } from './legacy-layout';

/**
 * The grid the legacy engine itself made for the fixture's devices: engine_base.js
 * `generateDefaultLayout('activity', { id }, devices)`, run in Node with its imports stubbed.
 * Its "Streaming Box" is no source there, so Back goes to the TV's Exit and Up and OK to the
 * receiver.
 */
const RECORDED: readonly (readonly [number, string, string, string, string?])[] = [
  [0, '3003', 'PowerToggle', 'PWR', 'danger'],
  [1, '3003', 'Source', 'INPUT'],
  [2, '3002', 'Home', 'HOME'],
  [3, '3003', 'Guide', 'GUIDE'],
  [4, '3003', 'Info', 'INFO'],
  [5, '3002', 'Menu', 'MENU'],
  [6, '3003', 'Exit', 'BACK'],
  [7, '3001', 'DirectionUp', '▲'],
  [10, '3001', 'VolumeUp', 'VOL +'],
  [11, '3002', 'DirectionLeft', '◀'],
  [12, '3001', 'Enter', 'OK', 'primary'],
  [13, '3002', 'DirectionRight', '▶'],
  [14, '3003', 'ChannelUp', 'CH +'],
  [15, '3001', 'VolumeDown', 'VOL -'],
  [16, '3002', 'SkipBack', 'REPLAY'],
  [17, '3002', 'DirectionDown', '▼'],
  [19, '3003', 'ChannelDown', 'CH -'],
  [20, '3001', 'Mute', 'MUTE', 'warning'],
  [25, '3002', 'Rewind', 'REW'],
  [26, '3002', 'PlayPause', 'PLAY', 'accent'],
  [29, '3002', 'FastForward', 'FF'],
  [35, '3003', 'Red', 'RED', 'danger'],
  [36, '3003', 'Green', 'GREEN', 'accent'],
  [37, '3003', 'Yellow', 'YELLOW', 'warning'],
  [38, '3003', 'Blue', 'BLUE', 'primary'],
];

/**
 * Another inventory, with the words and keys the fixture has not:
 * - a Bose soundbar known by its brand alone, with three spellings of Volume up (`Volume_Up`
 *   wins only with the locale order on lower case) and `Mute` stored before `mute` (equal in
 *   lower case, so the first stays first);
 * - an OLED display with both `Off` and `PowerOff`;
 * - a "Streaming" type and a DVR command;
 * - keys more than one kind of device has (Exit, the previous channel), which the ranking decides.
 * Recorded the same way, with each device's commands sorted by name as the legacy UI hands them
 * to the engine.
 */
const BEDROOM: Device[] = [
  {
    id: '4001',
    name: 'Bose 700',
    type: 'IR',
    commands: [
      'VolumeUp',
      'Volume+',
      'Volume_Up',
      'VolumeDown',
      'Mute',
      'mute',
      'PowerToggle',
      'Audio',
      'Last',
    ],
  },
  {
    id: '4002',
    name: 'Bedroom Screen',
    type: 'IR',
    model: 'OLED55',
    commands: [
      'PowerToggle',
      'PowerOff',
      'Off',
      'Input',
      'ChannelUp',
      'ChannelDown',
      'Guide',
      'Info',
      'Exit',
      'Red',
      'Green',
      'Yellow',
      'Blue',
    ],
  },
  {
    id: '4003',
    name: 'Box',
    type: 'Streaming',
    commands: [
      'DirectionUp',
      'DirectionDown',
      'DirectionLeft',
      'DirectionRight',
      'Select',
      'Back',
      'Home',
      'Menu',
      'Play',
      'Pause',
      'Stop',
      'Record',
      'DVR',
      'Rewind',
      'FastForward',
      'Subtitles',
      'Jump',
    ],
  },
];

const RECORDED_BEDROOM: readonly (readonly [number, string, string, string, string?])[] = [
  [0, '4002', 'PowerToggle', 'PWR', 'danger'],
  [1, '4002', 'Input', 'INPUT'],
  [2, '4003', 'Home', 'HOME'],
  [3, '4002', 'Guide', 'GUIDE'],
  [4, '4002', 'PowerOff', 'OFF', 'danger'],
  [5, '4003', 'Menu', 'MENU'],
  [6, '4003', 'Back', 'BACK'],
  [7, '4003', 'DirectionUp', '▲'],
  [8, '4002', 'Exit', 'EXIT'],
  [10, '4001', 'Volume_Up', 'VOL +'],
  [11, '4003', 'DirectionLeft', '◀'],
  [12, '4003', 'Select', 'OK', 'primary'],
  [13, '4003', 'DirectionRight', '▶'],
  [14, '4002', 'ChannelUp', 'CH +'],
  [15, '4001', 'VolumeDown', 'VOL -'],
  [17, '4003', 'DirectionDown', '▼'],
  [19, '4002', 'ChannelDown', 'CH -'],
  [20, '4001', 'Mute', 'MUTE', 'warning'],
  [21, '4001', 'Audio', 'AUDIO'],
  [23, '4003', 'Subtitles', 'SUB'],
  [24, '4001', 'Last', 'PREV'],
  [25, '4003', 'Rewind', 'REW'],
  [26, '4003', 'Play', 'PLAY', 'accent'],
  [27, '4003', 'Pause', 'PAUSE'],
  [28, '4003', 'Stop', 'STOP'],
  [29, '4003', 'FastForward', 'FF'],
  [30, '4003', 'Record', 'REC', 'danger'],
  [34, '4003', 'DVR', 'DVR'],
  [35, '4002', 'Red', 'RED', 'danger'],
  [36, '4002', 'Green', 'GREEN', 'accent'],
  [37, '4002', 'Yellow', 'YELLOW', 'warning'],
  [38, '4002', 'Blue', 'BLUE', 'primary'],
];

function recordedGrid(recorded = RECORDED): (LayoutButton | null)[] {
  const grid: (LayoutButton | null)[] = Array(40).fill(null);
  for (const [slot, deviceId, command, label, variant = ''] of recorded) {
    grid[slot] = {
      id: `btn_${Math.floor(slot / 5)}_${slot % 5}`,
      deviceId,
      command,
      label,
      variant,
    };
  }
  return grid;
}

/** The fields the legacy default sets, without the ids it gives each slot. */
const cells = (grid: (LayoutButton | null)[]) =>
  grid.map((button) => button && { ...button, id: undefined });

describe('legacyDefaultGrid', () => {
  it('makes the grid the legacy engine makes, cell for cell', () => {
    expect(cells(legacyDefaultGrid(remoteDevicesFixture))).toEqual(cells(recordedGrid()));
    expect(cells(legacyDefaultGrid(BEDROOM))).toEqual(cells(recordedGrid(RECORDED_BEDROOM)));
  });

  it("puts Off in Info's slot when a display device has one", () => {
    const tvWithOff: Device = { ...tv, commands: [{ name: 'PowerOff' }, ...tv.commands] };
    const devices = remoteDevicesFixture.map((device) => (device === tv ? tvWithOff : device));

    expect(legacyDefaultGrid(devices)[4]).toEqual({
      deviceId: '3003',
      command: 'PowerOff',
      label: 'OFF',
      variant: 'danger',
    });
  });
});

describe('isOldActivityDefault', () => {
  it('recognises the default the legacy remote saved', () => {
    expect(isOldActivityDefault(recordedGrid(), remoteDevicesFixture)).toBe(true);
  });

  it('leaves a grid the user edited to the user: moved, renamed, swapped or named by id', () => {
    const edits: ((grid: (LayoutButton | null)[]) => void)[] = [
      (grid) => grid.reverse(),
      (grid) => (grid[1] = { ...grid[1]!, label: 'TV SOURCE' }),
      // Same size, another button: Blue gives way to a second Input.
      (grid) => (grid[38] = { ...grid[1]!, label: 'INPUT 2' }),
      (grid) => (grid[26] = { ...grid[26]!, commandId: 'c_2' }),
      (grid) => (grid[12] = { ...grid[12]!, variant: 'accent' }),
      // The same command and caption, on another device.
      (grid) => (grid[20] = { ...grid[20]!, deviceId: '3003' }),
      (grid) => (grid[39] = { deviceId: '3004', command: 'Toggle', label: 'Lamp' }),
      // A grid of another size is not the legacy 5 by 8 one.
      (grid) => grid.splice(20),
    ];

    for (const edit of edits) {
      const grid = recordedGrid();
      edit(grid);
      expect(isOldActivityDefault(grid, remoteDevicesFixture)).toBe(false);
    }
  });
});
