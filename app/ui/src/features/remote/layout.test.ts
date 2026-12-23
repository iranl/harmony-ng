import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import {
  lamp,
  receiver,
  remoteDevicesFixture,
  setTopBox,
  streamer,
  tv,
} from '../../test/fixtures/remote';
import { bindKeys, roleKey } from './keys';
import {
  DEFAULT_ON_SCREEN,
  EDITABLE_KEYS,
  KEYPAD_KEY,
  onScreenKeys,
  savedKeyLabel,
  savedKeypadKeys,
  withSavedKeys,
} from './layout';
import { asKey, legacyKeypadCell } from './layout-edit';
import { legacyDefaultGrid } from './legacy-layout';

const bindings = bindKeys([receiver, streamer, tv]);
const tvWithVolume: Device = { ...tv, commands: [...tv.commands, { name: 'Volume+' }] };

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

  it('gives the saved buttons their colour, and none to the dark style or an unknown one', () => {
    const styles = ['primary', 'accent', 'warning', 'danger', '', 'glow', undefined];
    const grid = styles.map((variant) => ({ deviceId: '3004', command: 'Toggle', variant }));

    expect(
      onScreenKeys({ grid }, remoteDevicesFixture, bindings).map(({ tint }) => tint ?? null),
    ).toEqual(['blue', 'green', 'yellow', 'red', null, null, null]);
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

  it('keeps the fixed value of a Home Assistant command only, as the legacy remote sends it', () => {
    const lounge: Device = {
      id: '23',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [{ name: 'Input' }],
    };
    const combined: Device = {
      id: '24',
      name: 'TV',
      type: 'IR',
      commands: [
        { id: 'c_1', name: 'Volume', transport: 'ha' },
        { id: 'c_2', name: 'Sleep', transport: 'ir' },
      ],
    };
    const devices = [lounge, combined];
    const grid = [
      { deviceId: '23', command: 'Input', label: 'HDMI 2', value: 'HDMI 2' },
      { deviceId: '24', command: 'Volume', commandId: 'c_1', value: 40 },
      // A value left on another command is not sent (docs/API.md 12.4).
      { deviceId: '24', command: 'Sleep', commandId: 'c_2', value: 1 },
      { deviceId: '23', command: 'Input', label: 'Odd', value: { not: 'a value' } },
    ];

    expect(
      onScreenKeys({ grid }, devices, bindKeys(devices)).map(({ binding }) => binding?.value),
    ).toEqual(['HDMI 2', 40, undefined, undefined]);
  });

  it('makes the default again of a layout an older legacy remote saved from every device', () => {
    // Saved as it was made for every device: the keypad of devices the activity has not.
    const grid = legacyDefaultGrid(remoteDevicesFixture);
    const radio = bindKeys([receiver]);

    expect(onScreenKeys({ grid }, remoteDevicesFixture, radio)).toEqual(
      onScreenKeys(undefined, remoteDevicesFixture, radio),
    );
    // One button more, and it is the user's: the keys of the other devices stay.
    grid[39] = { deviceId: '3004', command: 'Toggle', label: 'Lamp' };
    const keys = onScreenKeys({ grid }, remoteDevicesFixture, radio);
    expect(keys.at(-1)?.label).toBe('Lamp');
    expect(keys.some(({ binding }) => binding?.device === streamer)).toBe(true);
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

describe('the keys a saved grid changes', () => {
  // The legacy default of the activity's devices: the receiver takes the volume.
  const scope = [receiver, streamer, tv];
  const legacy = legacyDefaultGrid(scope);
  const keypadCell = legacyKeypadCell(scope, remoteDevicesFixture);
  const volumeUp = EDITABLE_KEYS.get('volumeUp')!;
  const dvr = EDITABLE_KEYS.get('dvr')!;
  const withCell = (slot: number, cell: LayoutButton | null) =>
    legacy.map((each, at) => (at === slot ? cell : each));
  const tvVolume = { deviceId: tv.id, command: 'Volume+', label: 'VOL +' };
  const devices = [...remoteDevicesFixture.filter(({ id }) => id !== tv.id), tvWithVolume];

  it('gives each key a slot of the legacy grid, but Power and the default on-screen buttons', () => {
    expect(volumeUp).toBe(legacy.findIndex((cell) => cell?.label === 'VOL +'));
    expect(EDITABLE_KEYS.has('power')).toBe(false);
    for (const role of DEFAULT_ON_SCREEN) expect(EDITABLE_KEYS.has(role)).toBe(false);
    expect(EDITABLE_KEYS.size).toBe(27);
  });

  it('takes a key the legacy remote gave another device, its command one of the key’s', () => {
    const grid = withCell(volumeUp, tvVolume);

    expect(savedKeypadKeys(grid, devices, keypadCell)).toEqual({
      volumeUp: { device: tvWithVolume, command: { name: 'Volume+' } },
    });
    // The default's cells change nothing.
    expect(savedKeypadKeys(legacy, devices, keypadCell)).toEqual({});
  });

  it('takes any command the editor saved as the key, and only in that key’s slot', () => {
    const lampToggle = { deviceId: lamp.id, command: 'Toggle', label: 'VOL +' };

    expect(
      savedKeypadKeys(withCell(volumeUp, asKey(lampToggle, 'volumeUp')), devices, keypadCell),
    ).toEqual({ volumeUp: { device: lamp, command: { name: 'Toggle' }, label: 'Toggle' } });
    // Saved as the key, a cell like the legacy default's is the key all the same.
    const legacyVolume = asKey(legacy[volumeUp]!, 'volumeUp');
    expect(keypadCell(legacyVolume, volumeUp)).toBe(true);
    expect(savedKeypadKeys(withCell(volumeUp, legacyVolume), devices, keypadCell)).toEqual({
      volumeUp: { device: receiver, command: { name: 'VolumeUp' } },
    });
    // Moved by the legacy remote to another key's slot, or not saved as a key: a button.
    expect(
      savedKeypadKeys(withCell(dvr, asKey(lampToggle, 'volumeUp')), devices, keypadCell),
    ).toEqual({});
    expect(savedKeypadKeys(withCell(volumeUp, lampToggle), devices, keypadCell)).toEqual({});
  });

  it('leaves a button in a slot the default left empty an on-screen button', () => {
    const lights = { deviceId: lamp.id, command: 'Toggle', label: 'Lights' };
    const grid = withCell(dvr, lights);

    expect(legacy[dvr]).toBeNull();
    expect(savedKeypadKeys(grid, devices, keypadCell)).toEqual({});
    expect(
      captions(onScreenKeys({ grid }, devices, withSavedKeys(bindings, grid, devices, keypadCell))),
    ).toContain('Lights = Lamp: Toggle');
  });

  it('changes nothing with a device or a command that is gone', () => {
    for (const gone of [
      { ...tvVolume, deviceId: '9999' },
      { ...tvVolume, command: 'VolumeUpLoud', [KEYPAD_KEY]: 'volumeUp' },
    ]) {
      expect(savedKeypadKeys(withCell(volumeUp, gone), devices, keypadCell)).toEqual({});
    }
  });

  it('names a saved key by its own caption, else its command’s when that is none of the key’s', () => {
    const home = EDITABLE_KEYS.get('home')!;
    const scoped = [...devices, setTopBox];
    const keyOf = (command: string, label?: string) =>
      savedKeypadKeys(
        withCell(home, { deviceId: setTopBox.id, command, label, [KEYPAD_KEY]: 'home' }),
        scoped,
        keypadCell,
      ).home;

    // The admin's caption, on any command; blank is none.
    expect(keyOf('TVGuide', 'TV guide')?.label).toBe('TV guide');
    expect(keyOf('Home', 'Start')?.label).toBe('Start');
    expect(keyOf('TVGuide', '  ')?.label).toBe('TVGuide');
    // None: another command's name. The slot's legacy caption is none either, another slot's is
    // the admin's.
    expect(keyOf('TVGuide')?.label).toBe('TVGuide');
    expect(keyOf('TVGuide', 'HOME')?.label).toBe('TVGuide');
    expect(keyOf('TVGuide', 'MENU')?.label).toBe('MENU');
    // One of the key's commands keeps the key's own name and icon.
    expect(keyOf('Home', 'HOME')).toEqual({ device: setTopBox, command: { name: 'Home' } });
    expect(savedKeyLabel('home', home, { deviceId: '1', command: 'Home' }, { name: 'Home' })).toBe(
      undefined,
    );
  });

  it('gives the key the caption, and its role’s name back with none', async () => {
    await setLocale('en');
    const binding = { device: setTopBox, command: { name: 'TVGuide' } };

    expect(roleKey('menu', { menu: { ...binding, label: 'TV guide' } }).label).toBe('TV guide');
    expect(roleKey('menu', { menu: binding }).label).toBe('Menu');
  });

  it('puts a saved key over the others, for a layout that is the whole remote only', () => {
    const grid = withCell(volumeUp, tvVolume);
    const keys = withSavedKeys(bindings, grid, devices, keypadCell);

    expect(keys.volumeUp?.device.id).toBe(tv.id);
    expect(keys.volumeDown).toBe(bindings.volumeDown);
    // Shown on the keypad, it is no on-screen button.
    expect(captions(onScreenKeys({ grid }, devices, keys))).not.toContain(
      'VOL + = Living Room TV: Volume+ (repeats)',
    );
    expect(withSavedKeys(bindings, grid, devices)).toBe(bindings);
    expect(withSavedKeys(bindings, undefined, devices, keypadCell)).toBe(bindings);
  });
});
