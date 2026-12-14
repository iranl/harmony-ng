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

function recordedGrid(): (LayoutButton | null)[] {
  const grid: (LayoutButton | null)[] = Array(40).fill(null);
  for (const [slot, deviceId, command, label, variant = ''] of RECORDED) {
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
