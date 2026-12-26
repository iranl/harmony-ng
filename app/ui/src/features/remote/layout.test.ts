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
import { asKey } from '../../test/legacy-key';
import { bindKeys, roleKey, type RemoteKey } from './keys';
import {
  DEFAULT_ON_SCREEN,
  EDITABLE_KEYS,
  KEYPAD_KEY,
  legacyKeypadCell,
  savedButtons,
  savedKey,
  savedKeyLabel,
  savedKeypadKeys,
} from './layout';
import { legacyDefaultGrid } from './legacy-layout';

const bindings = bindKeys([receiver, streamer, tv]);
const tvWithVolume: Device = { ...tv, commands: [...tv.commands, { name: 'Volume+' }] };

/** The user's buttons of a saved grid, as keys. */
const buttonKeys = (...args: Parameters<typeof savedButtons>): RemoteKey[] =>
  savedButtons(...args).map((button) => savedKey(button, args[1])!);

/** Each key as `caption = device: command`, `(repeats)` when a hold repeats it. */
function captions(keys: RemoteKey[]): string[] {
  return keys.map(
    ({ label, binding, repeats }) =>
      `${label} = ${binding?.device.name}: ${binding?.command.name}${repeats ? ' (repeats)' : ''}`,
  );
}

describe('savedButtons', () => {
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

    expect(captions(buttonKeys(grid, remoteDevicesFixture, bindings))).toEqual([
      'TV power = Living Room TV: PowerToggle',
      'DirectionUp = AV Receiver: DirectionUp (repeats)',
      'Lamp = Lamp: Toggle (repeats)',
    ]);
  });

  it('gives the saved buttons their colour, and none to the dark style or an unknown one', () => {
    const styles = ['primary', 'accent', 'warning', 'danger', '', 'glow', undefined];
    const grid = styles.map((variant) => ({ deviceId: '3004', command: 'Toggle', variant }));

    expect(
      buttonKeys(grid, remoteDevicesFixture, bindings).map(({ tint }) => tint ?? null),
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

    expect(captions(buttonKeys(grid, remoteDevicesFixture, bindings))).toEqual([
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
    const [key] = buttonKeys(grid, [combined], keypad);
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
      buttonKeys(grid, devices, bindKeys(devices)).map(({ binding }) => binding?.value),
    ).toEqual(['HDMI 2', 40, undefined, undefined]);
  });

  it('gives a Home Assistant button its step, which goes on while the button is held', () => {
    const lamp: Device = {
      id: '23',
      name: 'Lamp',
      type: 'HomeAssistant',
      commands: [
        { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
        {
          name: 'Temperature',
          kind: 'slider',
          by: true,
          range: [15, 32],
          step: 0.5,
          unit: '°C',
          ha: { key: 'temperature' },
        },
      ],
    };
    const grid = [
      { deviceId: '23', command: 'Brightness', label: 'Dimmer', by: -5 },
      { deviceId: '23', command: 'Brightness', label: 'Low', value: 0.2 },
      { deviceId: '23', command: 'Brightness', label: 'Once', by: 5, holdRepeat: false },
      // A target changes once per press, however the button is named.
      { deviceId: '23', command: 'Temperature', label: 'Volume +', by: 1 },
    ];
    const keys = buttonKeys(grid, [lamp], bindKeys([lamp]));
    // A step left on another device's command is not sent.
    const tv: Device = { id: '25', name: 'TV', type: 'IR', commands: [{ name: 'Sleep' }] };
    const [other] = buttonKeys([{ deviceId: '25', command: 'Sleep', by: 5 }], [tv], bindKeys([tv]));
    expect(other?.binding).toEqual({ device: tv, command: { name: 'Sleep' } });
    // The same target through a Combined device's command, and a command that sends once per press.
    const room: Device = {
      id: '24',
      name: 'Room',
      type: 'Combined',
      commands: [
        { name: 'Warmer', transport: 'ha', ha: { device: '23', key: 'temperature' } },
        {
          name: 'Once',
          commandClass: 'fire_once',
          transport: 'ha',
          ha: { device: '23', key: 'brightness' },
        },
        { name: 'Light', transport: 'ha', ha: { device: '23', key: 'brightness' } },
      ],
    };
    const through = ['Warmer', 'Once', 'Light'].map((command) => ({
      deviceId: '24',
      command,
      by: 1,
    }));
    expect(
      buttonKeys(through, [room, lamp], bindKeys([room, lamp])).map(({ repeats }) => repeats),
    ).toEqual([false, false, true]);
    expect(keys.map(({ binding }) => [binding?.value, binding?.by])).toEqual([
      [undefined, -5],
      [0.2, undefined],
      [undefined, 5],
      [undefined, 1],
    ]);
    expect(keys.map(({ repeats }) => repeats)).toEqual([true, false, false, false]);
    // Without a label of its own, a button is named with its step.
    const plain = [
      { deviceId: '23', command: 'Brightness', by: 5 },
      { deviceId: '23', command: 'Brightness', value: 0.2 },
    ];
    expect(buttonKeys(plain, [lamp], bindKeys([lamp])).map(({ label }) => label)).toEqual([
      'Brightness +5 %',
      'Brightness',
    ]);
  });

  it('gives none for a layout an older legacy remote saved from every device', () => {
    // Saved as it was made for every device: the keypad of devices the activity has not.
    const grid = legacyDefaultGrid(remoteDevicesFixture);
    const radio = bindKeys([receiver]);

    expect(savedButtons(grid, remoteDevicesFixture, radio)).toEqual([]);
    // One button more, and it is the user's: the keys of the other devices stay.
    grid[39] = { deviceId: '3004', command: 'Toggle', label: 'Lamp' };
    const keys = buttonKeys(grid, remoteDevicesFixture, radio);
    expect(keys.at(-1)?.label).toBe('Lamp');
    expect(keys.some(({ binding }) => binding?.device === streamer)).toBe(true);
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
    expect(captions(buttonKeys(grid, devices, bindings, keypadCell))).toContain(
      'Lights = Lamp: Toggle',
    );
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
});
