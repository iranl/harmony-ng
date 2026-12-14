import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { Device } from '../../lib/services/types';
import { receiver, remoteDevicesFixture, streamer, tv } from '../../test/fixtures/remote';
import { bindKeys, legacyDefaultButtons } from './keys';
import { onScreenKeys } from './layout';

const bindings = bindKeys([receiver, streamer, tv]);

/** Each key as `caption = device: command`, `(repeats)` when a hold repeats it. */
function captions(keys: ReturnType<typeof onScreenKeys>): string[] {
  return keys.map(
    ({ label, binding, repeats }) =>
      `${label} = ${binding?.device.name}: ${binding?.command.name}${repeats ? ' (repeats)' : ''}`,
  );
}

describe('onScreenKeys', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('keeps the saved buttons in their order, without those whose device or command is gone', () => {
    const grid = [
      { deviceId: '3003', command: 'PowerToggle', label: 'TV power' },
      null,
      // The device was deleted, then the command.
      { deviceId: '9999', command: 'Power', label: 'Gone' },
      { deviceId: '3001', command: 'Sleep', label: 'Gone too' },
      // Names match as the legacy remote matched them; the caption defaults to the command.
      { deviceId: '3001', command: 'direction up', label: '' },
      // A device outside the activity is still the Hub's.
      { deviceId: '3004', command: 'Toggle', label: 'Lamp', holdRepeat: true },
    ];

    expect(captions(onScreenKeys({ grid }, remoteDevicesFixture, bindings))).toEqual([
      'TV power = Living Room TV: PowerToggle',
      'DirectionUp = AV Receiver: DirectionUp (repeats)',
      'Lamp = Lamp: Toggle (repeats)',
    ]);
  });

  it('leaves out the keys of a whole remote saved by the legacy one, which the keypad has', () => {
    // As the legacy default layout fills the grid: the keypad's keys, More keys' and the colour
    // keys, then power and the buttons the keypad has no place for.
    const grid = [
      { deviceId: '3002', command: 'DirectionUp', label: '▲' },
      { deviceId: '3002', command: 'Select', label: 'OK' },
      { deviceId: '3002', command: 'Home', label: 'HOME' },
      { deviceId: '3002', command: 'Menu', label: 'MENU' },
      { deviceId: '3001', command: 'VolumeUp', label: 'VOL +' },
      { deviceId: '3001', command: 'Mute', label: 'MUTE' },
      { deviceId: '3003', command: 'Guide', label: 'GUIDE' },
      { deviceId: '3003', command: 'Red', label: '' },
      { deviceId: '3003', command: 'PowerToggle', label: 'PWR' },
      { deviceId: '3003', command: 'Source', label: 'INPUT' },
      { deviceId: '3002', command: 'SkipBack', label: 'REPLAY' },
    ];

    expect(captions(onScreenKeys({ grid }, remoteDevicesFixture, bindings))).toEqual([
      'PWR = Living Room TV: PowerToggle',
      'INPUT = Living Room TV: Source',
      'REPLAY = Streaming Box: SkipBack (repeats)',
    ]);
  });

  it('sends the command a button names by id, among one name on two transports', () => {
    const combined: Device = {
      id: '50',
      name: 'Combined',
      type: 'Combined',
      commands: [
        { id: 'c_1', name: 'Play', transport: 'tcp' },
        { id: 'c_2', name: 'Play', transport: 'ir' },
        { id: 'c_3', name: 'Rewind', transport: 'ir' },
      ],
    };
    const grid = [{ deviceId: '50', command: 'Play', commandId: 'c_2' }];

    // The keypad's Play sends the first one: the button sends another command, and stays.
    const keypad = bindKeys([combined]);
    expect(keypad.play?.command.id).toBe('c_1');
    const [key] = onScreenKeys({ grid }, [combined], keypad);
    expect(key?.binding?.command).toEqual({ id: 'c_2', name: 'Play', transport: 'ir' });
  });

  it('makes the default again of a layout an older legacy remote saved from every device', () => {
    // As it was made for every device, then saved: the keypad of devices the activity has not.
    const grid = [
      ...legacyDefaultButtons(remoteDevicesFixture).map(({ device, command }) => ({
        deviceId: device.id,
        command: command.name,
        label: command.name.toUpperCase(),
      })),
      null,
    ];
    const radio = bindKeys([receiver]);

    expect(onScreenKeys({ grid }, remoteDevicesFixture, radio)).toEqual(
      onScreenKeys(undefined, remoteDevicesFixture, radio),
    );
    // One button more, and it is the user's: the keys of the other devices stay.
    const edited = { grid: [...grid, { deviceId: '3004', command: 'Toggle', label: 'Lamp' }] };
    const keys = onScreenKeys(edited, remoteDevicesFixture, radio);
    expect(keys.at(-1)?.label).toBe('Lamp');
    expect(keys.some(({ binding }) => binding?.device === streamer)).toBe(true);
  });

  it('puts Off in place of Info in the legacy default, as the legacy remote does', () => {
    const tvWithOff: Device = { ...tv, commands: [...tv.commands, { name: 'PowerOff' }] };
    const names = (devices: Device[]) =>
      legacyDefaultButtons(devices).map(({ command }) => command.name);

    expect(names([tv])).toContain('Info');
    expect(names([tvWithOff])).toContain('PowerOff');
    expect(names([tvWithOff])).not.toContain('Info');
  });

  it('gives the default buttons when none is saved, or none is left', () => {
    const defaults = [
      'Input = Living Room TV: Source',
      'Replay = Streaming Box: SkipBack (repeats)',
    ];

    expect(captions(onScreenKeys(undefined, remoteDevicesFixture, bindings))).toEqual(defaults);
    const gone = { grid: [{ deviceId: '9999', command: 'Power' }] };
    expect(captions(onScreenKeys(gone, remoteDevicesFixture, bindings))).toEqual(defaults);
  });
});
