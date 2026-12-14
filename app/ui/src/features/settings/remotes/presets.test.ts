import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { numbersDevice, presetBinding, presetChanges } from './presets';

const box = {
  id: '3',
  name: 'Box',
  commands: ['Direction Up', 'OK', 'Vol-Up', 'Mute', 'PlayPause', ...'0123456789', 'Dash', '#'],
} as unknown as Device;

describe('presets', () => {
  it('binds each key to the first command name the device has, without case or punctuation', () => {
    const changes = presetChanges('navigation', box, { Select: { command: 'Enter' } });
    expect(changes).toEqual([
      { key: 'DirectionUp', command: 'Direction Up', replaces: null },
      { key: 'Select', command: 'OK', replaces: { command: 'Enter' } },
      { key: 'VolumeUp', command: 'Vol-Up', replaces: null },
      { key: 'VolumeMute', command: 'Mute', replaces: null },
      { key: 'Play', command: 'PlayPause', replaces: null },
      { key: 'Pause', command: 'PlayPause', replaces: null },
    ]);
  });

  it('binds the number keys, the dash and Enter', () => {
    const changes = presetChanges('numbers', box, {});
    expect(changes.map((change) => `${change.key}=${change.command}`)).toEqual([
      ...Array.from({ length: 10 }, (_, n) => `Number${n}=${n}`),
      'NumberEnter=#',
      'NumberPlus=Dash',
    ]);
    expect(presetBinding('3', '5')).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '3',
      command: '5',
    });
  });

  it('offers the first device with all ten digits for the number keys', () => {
    const tv = { id: '1', name: 'TV', commands: ['1', '2'] } as unknown as Device;
    expect(numbersDevice([tv, box])).toBe(box);
    expect(numbersDevice([tv])).toBeUndefined();
  });
});
