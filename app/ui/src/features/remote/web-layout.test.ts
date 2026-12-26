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
import { bindKeys, type KeyRole } from './keys';
import { EDITABLE_KEYS, legacyKeypadCell } from './layout';
import { legacyDefaultGrid } from './legacy-layout';
import { usableKeys, usableSections, webLayout, webRemote, type LayoutSource } from './web-layout';

const scope = [receiver, streamer, tv];
const source: LayoutSource = {
  bindings: bindKeys(scope),
  devices: remoteDevicesFixture,
  keypadCell: legacyKeypadCell(scope, remoteDevicesFixture),
};
const lampToggle = { deviceId: lamp.id, command: 'Toggle' };

/** The remote of activity 1 with these stored layouts. */
const remoteOf = (layouts: Record<string, unknown>, from = source) =>
  webRemote(webLayout(layouts as never, 'activity_1', from), from);

/** Each usable section as `title: caption, caption`, an empty slot as `-`. */
const shown = (remote: ReturnType<typeof remoteOf>) =>
  usableSections(remote.sections).map(
    ({ title, keys }) => `${title}: ${keys.map((key) => key?.label ?? '-').join(', ')}`,
  );

/** The captions of the three places below the arrows, an empty one as `-`. */
const places = (remote: ReturnType<typeof remoteOf>) =>
  usableKeys(remote.below).map((key) => key?.label ?? '-');
const DEFAULT_PLACES = ['Home', 'Back', 'Exit'];

const DEFAULT = [
  'Playback: Rewind, Play, Fast forward, Replay',
  'Navigation: Menu, Channel up, Channel down',
  'Other keys: Guide, Info',
  'Colour keys: Red, Green, Yellow, Blue',
  'On-screen buttons: Input',
];

/** The legacy grid of the activity, changed in some slots. */
const legacy = (cells: Record<number, LayoutButton>) => ({
  grid: legacyDefaultGrid(scope).map((cell, slot) => cells[slot] ?? cell),
});
const slotOf = (role: KeyRole) => EDITABLE_KEYS.get(role)!;

describe('the web remote’s layout', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('makes a default of the keys the devices have, with the whole block', () => {
    const remote = remoteOf({});

    expect(shown(remote)).toEqual(DEFAULT);
    expect(places(remote)).toEqual(DEFAULT_PLACES);
    expect(Object.values(remote.block!).map(({ label }) => label)).toEqual([
      'Up',
      'Left',
      'OK',
      'Right',
      'Down',
      'Volume down',
      'Mute',
      'Volume up',
    ]);
  });

  it('is the same default for a legacy layout never edited', () => {
    expect(shown(remoteOf({ activity_1: legacy({}) }))).toEqual(DEFAULT);
    const every = { grid: legacyDefaultGrid(remoteDevicesFixture) };
    expect(shown(remoteOf({ activity_1: every }))).toEqual(DEFAULT);
  });

  it('keeps the buttons and the changed keys of a legacy layout, in the new arrangement', () => {
    const remote = remoteOf({
      activity_1: legacy({
        [slotOf('mute')]: asKey({ ...lampToggle, variant: 'warning' }, 'mute'),
        [slotOf('guide')]: asKey(
          { ...lampToggle, label: 'Lights', variant: 'danger', holdRepeat: true },
          'guide',
        ),
        // Slots the legacy default leaves empty.
        9: {
          deviceId: receiver.id,
          command: 'InputHdmi1',
          label: 'Console',
          variant: 'accent',
          holdRepeat: true,
        },
        39: { deviceId: tv.id, command: 'PowerToggle', label: 'TV power' },
      }),
    });

    expect(remote.block!.mute).toMatchObject({ role: 'mute', label: 'Toggle' });
    expect(remote.block!.mute.tint).toBeUndefined();
    expect(shown(remote)).toContain('Other keys: Lights, Info');
    expect(remote.key('guide')).toMatchObject({
      label: 'Lights',
      tint: 'red',
      repeats: true,
      binding: { device: lamp },
    });
    const buttons = remote.sections.at(-1)!;
    expect(buttons.title).toBe('On-screen buttons');
    expect(buttons.keys.map((key) => [key?.label, key?.tint, key?.repeats])).toEqual(
      expect.arrayContaining([
        ['Console', 'green', true],
        ['TV power', undefined, false],
      ]),
    );
    expect(buttons.keys.map((key) => key?.label).indexOf('Console')).toBeLessThan(
      buttons.keys.map((key) => key?.label).indexOf('TV power'),
    );
  });

  it('keeps every button of a full, customised legacy layout, in its order', () => {
    // All 40 places filled: scenes, the Guide key renamed in its place, two buttons that send
    // what keys of the remote send.
    const scenes = Array.from({ length: 40 }, (_, slot) => `Scene ${slot}`);
    const box: Device = { ...setTopBox, commands: scenes.map((name) => ({ name })) };
    const colours = [undefined, 'primary', 'accent', 'warning', 'danger'];
    const tints = [undefined, 'blue', 'green', 'yellow', 'red'];
    const grid = scenes.map((command, slot) => ({
      deviceId: box.id,
      command,
      label: `Name ${slot}`,
      variant: colours[slot % 5],
      holdRepeat: slot % 2 === 0,
    }));
    const guide = slotOf('guide');
    grid[guide] = { ...grid[guide]!, deviceId: tv.id, command: 'Guide', variant: 'danger' };
    grid[9] = { ...grid[9]!, deviceId: receiver.id, command: 'Mute' };
    grid[31] = { ...grid[31]!, deviceId: tv.id, command: 'Guide' };

    const layouts = { activity_1: { grid } };
    const before = structuredClone(layouts);
    const remote = remoteOf(layouts, { ...source, devices: [...remoteDevicesFixture, box] });

    const buttons = remote.sections.at(-1)!;
    expect(buttons.title).toBe('On-screen buttons');
    expect(
      buttons.keys.map((key) => ({
        deviceId: key?.binding?.device.id,
        command: key?.binding?.command.name,
        label: key?.label,
        tint: key?.tint,
        repeats: key?.repeats,
      })),
    ).toEqual(
      grid
        .map(({ deviceId, command, label, holdRepeat }, slot) => ({
          deviceId,
          command,
          label,
          tint: tints[slot % 5],
          repeats: holdRepeat,
        }))
        .filter((_, slot) => slot !== guide),
    );
    // Their legacy slots have other buttons, so these keys are the app's own.
    expect(places(remote)).toEqual(DEFAULT_PLACES);
    // The renamed key is in its section, among the app's own; the legacy layout is as it was.
    expect(shown(remote).slice(0, -1)).toEqual(
      DEFAULT.slice(0, -1).map((section) => section.replace('Guide', `Name ${guide}`)),
    );
    expect(remote.key('guide')).toMatchObject({
      tint: 'red',
      binding: { device: tv, command: { name: 'Guide' } },
    });
    expect(layouts).toEqual(before);
  });

  it('gives a changed key no colour when it has the style of its legacy slot', () => {
    // The legacy default draws PLAY with the accent style, which nobody chose.
    const play = EDITABLE_KEYS.get('play')!;
    const cell = { ...lampToggle, variant: 'accent' };
    const remote = remoteOf({ activity_1: legacy({ [play]: asKey(cell, 'play') }) });

    expect(remote.key('play')).toMatchObject({ label: 'Toggle', tint: undefined });
  });

  it('reads the new record alone once there is one, and an empty one as the default', () => {
    const activity_1 = legacy({ 9: { ...lampToggle, label: 'Lamp' } });

    expect(shown(remoteOf({ activity_1, web_activity_1: {} }))).toEqual(DEFAULT);
    expect(
      shown(
        remoteOf({
          activity_1,
          web_activity_1: {
            sections: [
              { preset: 'playback', keys: [{ key: 'rewind' }, null, { key: 'play' }, null] },
              { title: 'My lights', keys: [{ ...lampToggle, label: 'Lamp 2' }] },
              { title: 'Empty', keys: [null, null] },
            ],
          },
        }),
      ),
    ).toEqual(['Playback: Rewind, -, Play', 'My lights: Lamp 2']);
  });

  it('leaves a gap for a key whose device or command is gone, so the others stay in place', () => {
    const keys = [
      { deviceId: '9999', command: 'Power', label: 'Gone' },
      { key: 'pause' },
      { key: 'play', deviceId: '9999', command: 'Play' },
    ];

    // Pause has no command here; Play goes back to the app's own command.
    expect(shown(remoteOf({ web_activity_1: { sections: [{ title: 'A', keys }] } }))).toEqual([
      'A: -, -, Play',
    ]);
  });

  it('gives a key back its own look when its command is gone, but keeps a renamed one', () => {
    const look = { label: 'Netflix', variant: 'danger', holdRepeat: true };
    const keys = [
      { key: 'guide', deviceId: '9999', command: 'Netflix', ...look },
      { key: 'info', deviceId: tv.id, command: 'Netflix', ...look },
      { key: 'home', ...look },
    ];
    const mute = { deviceId: '9999', command: 'Night', label: 'Night' };
    const plain = remoteOf({});
    const remote = remoteOf({
      web_activity_1: { block: { keys: { mute } }, sections: [{ keys }] },
    });

    expect(remote.key('guide')).toEqual(plain.key('guide'));
    expect(remote.key('info')).toEqual(plain.key('info'));
    expect(remote.block!.mute).toEqual(plain.block!.mute);
    expect(remote.key('home')).toEqual({
      ...plain.key('home'),
      label: 'Netflix',
      captioned: true,
      tint: 'red',
      repeats: true,
    });
  });

  describe('the three places below the arrows (BUTTON_EDITING_DESIGN 4.3)', () => {
    const own = { ...lampToggle, label: 'Lights', variant: 'danger', holdRepeat: true };
    const back = { deviceId: streamer.id, command: 'Back' };
    /** Every key shown outside the block, in its order. */
    const all = (remote: ReturnType<typeof remoteOf>) =>
      [...remote.below, ...remote.sections.flatMap(({ keys }) => keys)].flatMap((key) =>
        key ? [key.role ?? key.label] : [],
      );

    it('are Home, Back and Exit with nothing stored, or neither sections nor places', () => {
      for (const web_activity_1 of [undefined, {}, { block: { keys: { mute: own } } }]) {
        const remote = remoteOf({ web_activity_1 });
        expect(places(remote)).toEqual(DEFAULT_PLACES);
        expect(shown(remote)).toEqual(DEFAULT);
        expect(new Set(all(remote)).size).toBe(all(remote).length);
      }
    });

    it('have the command, name and colour a legacy layout gave these keys', () => {
      const remote = remoteOf({ activity_1: legacy({ [slotOf('home')]: asKey(own, 'home') }) });

      expect(places(remote)).toEqual(['Lights', 'Back', 'Exit']);
      expect(remote.below[0]).toMatchObject({
        role: 'home',
        tint: 'red',
        repeats: true,
        binding: { device: lamp },
      });
      expect(shown(remote)).toContain(DEFAULT[1]);
      expect(new Set(all(remote)).size).toBe(all(remote).length);
    });

    it('leave out a key that a button of a legacy layout replaces, and keep its place', () => {
      const button = { ...back, label: 'Return', variant: 'accent' };
      const remote = remoteOf({ activity_1: legacy({ 9: button }) });

      expect(places(remote)).toEqual(['Home', '-', 'Exit']);
      expect(remote.below[1]).toBeNull();
      expect(shown(remote).at(-1)).toContain('Return');
      expect(all(remote)).not.toContain('back');
    });

    it('are empty for sections saved before there were places, which stay as they are', () => {
      const keys = [{ key: 'back' }, null, { key: 'home', ...own }, { key: 'menu' }];
      const web_activity_1 = { sections: [{ preset: 'navigation', keys }] };
      const layout = webLayout({ web_activity_1 } as never, 'activity_1', source);

      expect(layout.block.below).toEqual([null, null, null]);
      expect(layout.sections).toEqual(web_activity_1.sections);
      expect(shown(remoteOf({ web_activity_1 }))).toEqual(['Navigation: Back, -, Lights, Menu']);
    });

    it('are as saved, also without sections', () => {
      const block = { below: [{ key: 'play' }, null, own] };
      const sections = [{ title: 'A', keys: [null, { key: 'exit' }] }];

      const remote = remoteOf({ web_activity_1: { block, sections } });
      expect(places(remote)).toEqual(['Play', '-', 'Lights']);
      expect(shown(remote)).toEqual(['A: -, Exit']);
      expect(remote.key('play')).toBe(remote.below[0]);

      const only = remoteOf({ web_activity_1: { block: { below: [null, { key: 'back' }] } } });
      expect(places(only)).toEqual(['-', 'Back', '-']);
      expect(shown(only)).toEqual(DEFAULT);
    });

    it('leave a key of the app’s to the section that has it too, but no button of the user’s', () => {
      const web_activity_1 = {
        block: { below: [{ key: 'home' }, { key: 'back', ...own }, lampToggle] },
        sections: [{ title: 'A', keys: [{ key: 'back' }, lampToggle] }],
      };
      const remote = remoteOf({ web_activity_1 });

      expect(places(remote)).toEqual(['Home', '-', 'Toggle']);
      expect(shown(remote)).toEqual(['A: Back, Toggle']);
      expect(remote.key('back')?.binding?.device).toBe(streamer);
      // What the next save stores.
      expect(webLayout({ web_activity_1 } as never, 'activity_1', source).block.below).toEqual([
        { key: 'home' },
        null,
        lampToggle,
      ]);
    });

    it('keep the place of a key that no device has, to be given a command', () => {
      const devices = [receiver, tv];
      const remote = remoteOf({}, { bindings: bindKeys(devices), devices });

      // The TV has Exit but no Back: Back sends it, and Exit has nothing left to send.
      expect(places(remote)).toEqual(['-', 'Back', '-']);
      expect(remote.below.map((key) => [key?.role, key?.binding?.command.name])).toEqual([
        ['home', undefined],
        ['back', 'Exit'],
        ['exit', undefined],
      ]);
    });

    it('are hidden with the block, which keeps them', () => {
      const web_activity_1 = { block: { hidden: true, below: [{ key: 'home' }, null, own] } };

      expect(remoteOf({ web_activity_1 }).below).toEqual([]);
      expect(webLayout({ web_activity_1 } as never, 'activity_1', source).block).toEqual(
        web_activity_1.block,
      );
    });
  });

  it('sends the step of a thermostat of a Combined device once, however long the key is held', () => {
    const heating: Device = {
      id: '23',
      name: 'Heating',
      type: 'HomeAssistant',
      commands: [
        {
          name: 'Temperature',
          kind: 'slider',
          by: true,
          range: [15, 32],
          step: 0.5,
          unit: '°C',
          ha: { key: 'temperature' },
        },
        { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
      ],
    };
    const room: Device = {
      id: '24',
      name: 'Room',
      type: 'Combined',
      commands: [
        { name: 'Warmer', transport: 'ha', ha: { device: '23', key: 'temperature' } },
        { name: 'Light', transport: 'ha', ha: { device: '23', key: 'brightness' } },
      ],
    };
    const from = { ...source, devices: [...remoteDevicesFixture, heating, room] };
    const keys = ['Warmer', 'Light'].map((command) => ({
      key: 'volumeUp',
      deviceId: '24',
      command,
      by: 1,
    }));
    const shownKeys = usableSections(
      remoteOf({ web_activity_1: { sections: [{ keys }] } }, from).sections,
    ).flatMap((section) => section.keys);
    expect(shownKeys.map((key) => [key?.label, key?.binding?.by, key?.repeats])).toEqual([
      ['Warmer +1 °C', 1, false],
      ['Light +1 %', 1, true],
    ]);
  });

  it('does not fail on a record it cannot read', () => {
    const records = [
      null,
      'text',
      { block: 3, sections: 'x' },
      { block: { below: 'x' } },
      { block: { below: [3, { key: 'warp' }, 'a', {}] }, sections: [] },
      { block: { keys: { mute: 'x' } }, sections: [1, null, {}, { keys: 5 }] },
      { sections: [{ preset: 'constructor', title: 4, keys: [7, 'a', {}, { key: 'warp' }] }] },
    ];
    for (const web_activity_1 of records) {
      const remote = remoteOf({ web_activity_1 });
      expect(remote.block!.mute.label).toBe('Mute');
      expect(shown(remote).length).toBeOneOf([0, DEFAULT.length]);
    }
  });

  it('gives the keyboard no key of a hidden block, and the shown key for the others', () => {
    const remote = remoteOf({
      web_activity_1: {
        block: { hidden: true },
        sections: [{ title: '', keys: [{ key: 'back', ...lampToggle }, { key: 'mute' }] }],
      },
    });

    expect(remote.block).toBeNull();
    expect(remote.sections[0]!.title).toBeNull();
    expect(remote.key('up')).toBeNull();
    // In the grid, a key of the block is there again.
    expect(remote.key('mute')?.binding?.device).toBe(receiver);
    expect(remote.key('back')?.binding?.device).toBe(lamp);
    // Not shown, it sends what the devices have.
    expect(remote.key('play')?.binding?.device).toBe(streamer);
  });
});
