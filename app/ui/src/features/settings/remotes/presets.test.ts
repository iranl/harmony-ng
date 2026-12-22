import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { inventoryFixture } from '../../../test/fixtures/inventory';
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

  it('binds the colour keys', () => {
    const enigma = {
      id: '4',
      name: 'DVR',
      commands: ['Red', 'Green', 'Yellow', 'Blue', 'Button Red'],
    } as unknown as Device;
    expect(presetChanges('navigation', enigma, {})).toEqual(
      ['Red', 'Green', 'Yellow', 'Blue'].map((key) => ({ key, command: key, replaces: null })),
    );
  });

  it('binds the number keys, the dash and Enter', () => {
    const changes = presetChanges('numbers', box, {});
    expect(changes.map((change) => `${change.key}=${change.command}`)).toEqual([
      ...Array.from({ length: 10 }, (_, n) => `Number${n}=${n}`),
      'NumberEnter=#',
      'NumberPlus=Dash',
    ]);
    expect(presetBinding(box, '3', { command: '5', replaces: null })).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '3',
      command: '5',
    });
  });

  it('keeps a fixed value only over a binding to the same device and command', () => {
    // docs/API.md 12.4, as the editor: another command, device or slot drops it
    const ok = { type: 'command', action: 'device_cmd', deviceId: '3', command: 'OK', value: 2 };
    expect(presetBinding(box, '3', { command: 'OK', replaces: ok })).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '3',
      command: 'OK',
      value: 2,
    });
    expect(presetBinding(box, '3', { command: 'Mute', replaces: ok })).not.toHaveProperty('value');
    const tvOk = { ...ok, deviceId: '1' };
    expect(presetBinding(box, '3', { command: 'OK', replaces: tvOk })).not.toHaveProperty('value');
    expect(presetBinding(null, '3', { command: 'OK', replaces: ok })).not.toHaveProperty('value');

    // A preset names the first Play of the receiver: only a binding to that one keeps its value.
    const receiver = inventoryFixture.devices[3] as Device;
    const play = { type: 'command', action: 'device_cmd', deviceId: '2004', command: 'Play' };
    const tcp = { ...play, commandId: 'c_00000001', transport: 'tcp', value: 5 };
    const ir = { ...play, commandId: 'c_00000002', transport: 'ir', value: 5 };
    expect(presetBinding(receiver, '2004', { command: 'Play', replaces: tcp }).value).toBe(5);
    expect(presetBinding(receiver, '2004', { command: 'Play', replaces: ir })).not.toHaveProperty(
      'value',
    );
  });

  it('offers the first device with all ten digits for the number keys', () => {
    const tv = { id: '1', name: 'TV', commands: ['1', '2'] } as unknown as Device;
    expect(numbersDevice([tv, box])).toBe(box);
    expect(numbersDevice([tv])).toBeUndefined();
  });
});
