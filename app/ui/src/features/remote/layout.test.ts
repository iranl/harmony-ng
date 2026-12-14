import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { Device } from '../../lib/services/types';
import { receiver, remoteDevicesFixture, streamer, tv } from '../../test/fixtures/remote';
import { bindKeys } from './keys';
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
      { deviceId: '3003', command: 'Red', label: 'Teletext' },
      null,
      // The device was deleted, then the command.
      { deviceId: '9999', command: 'Power', label: 'Gone' },
      { deviceId: '3001', command: 'Sleep', label: 'Gone too' },
      // Names match as the legacy remote matched them; the caption defaults to the command.
      { deviceId: '3001', command: 'volume+', label: '' },
      // A device outside the activity is still the Hub's.
      { deviceId: '3004', command: 'Toggle', label: 'Lamp', holdRepeat: true },
    ];

    expect(captions(onScreenKeys({ grid }, remoteDevicesFixture, bindings))).toEqual([
      'Teletext = Living Room TV: Red',
      'VolumeUp = AV Receiver: VolumeUp (repeats)',
      'Lamp = Lamp: Toggle (repeats)',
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
      ],
    };
    const grid = [{ deviceId: '50', command: 'Play', commandId: 'c_2' }];

    const [key] = onScreenKeys({ grid }, [combined], {});
    expect(key?.binding?.command).toEqual({ id: 'c_2', name: 'Play', transport: 'ir' });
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
