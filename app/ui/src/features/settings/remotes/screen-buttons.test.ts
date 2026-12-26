import { describe, expect, it } from 'vitest';
import type { Device, DeviceCommand, RemoteSlotMap } from '../../../lib/services/types';
import { haLightsFixture } from '../../../test/fixtures/haDevices';
import { lamp, movieActivity, receiver } from '../../../test/fixtures/remote';
import { rfMappingFixture } from '../../../test/fixtures/rfMapping';
import { keyMapOf } from './button-map';
import {
  changeScreenButtons,
  deviceScreenButtons,
  favoritesOption,
  MAX_SCREEN_BUTTONS,
  newButtonDevice,
  screenButtonForm,
  screenButtonFromForm,
  slotScreenEntries,
  storedScreenButtons,
  widthOf,
  withFavoritesOption,
  withScreenButtons,
  type ScreenButton,
  type ScreenButtonsAt,
} from './screen-buttons';

/** A device with one name on two transports, as a combined device has (docs/API.md 3.10). */
const combined: Device = {
  id: '3005',
  name: 'Projector',
  type: 'IR',
  commands: [
    { id: 'a1', name: 'PowerOn', transport: 'ir' },
    { id: 'b2', name: 'PowerOn', transport: 'http' },
  ],
};
const devices = [receiver, lamp, combined];
const movie: ScreenButtonsAt = { scope: 'activity', activityId: '1101' };
const lampPage: ScreenButtonsAt = { scope: 'device', deviceId: lamp.id };

const movieButtons = (): ScreenButton[] => [
  { label: 'Mute', deviceId: receiver.id, command: 'Mute', icon: 'mute.png' },
  { label: 'Sleep', action: 'sleep_timer', icon: 'footermenu_sleeptimer.png' },
];

/** A slot's map as docs/API.md 7.6 shows it, with a key binding beside each list. */
function map(): RemoteSlotMap {
  return {
    activities: {
      '1101': {
        Mute: { action: 'device_cmd', deviceId: receiver.id, command: 'Mute' },
        screen_buttons: movieButtons(),
      },
    },
    devices: { [lamp.id]: { Select: { deviceId: lamp.id, command: 'Toggle' } } },
  };
}

describe('screen buttons', () => {
  it('reads an activity’s list, none when it has none, and a device page without one as null', () => {
    expect(storedScreenButtons(map(), movie)).toHaveLength(2);
    expect(storedScreenButtons(map(), { scope: 'activity', activityId: '9' })).toEqual([]);
    expect(storedScreenButtons(map(), lampPage)).toBeNull();
  });

  it('keeps an entry that is no object in its place, as the Hub counts it', () => {
    const odd = map();
    odd.activities['1101']!.screen_buttons = [null, { label: 'B' }] as unknown as ScreenButton[];

    expect(storedScreenButtons(odd, movie)).toEqual([{}, { label: 'B' }]);
  });

  it('shows a device page as the Hub does: each command, picked by its own id', () => {
    expect(deviceScreenButtons(combined)).toEqual([
      { label: 'PowerOn', deviceId: '3005', command: 'PowerOn', commandId: 'a1', transport: 'ir' },
      {
        label: 'PowerOn',
        deviceId: '3005',
        command: 'PowerOn',
        commandId: 'b2',
        transport: 'http',
      },
    ]);
    expect(deviceScreenButtons(null)).toEqual([]);
  });

  it('starts a device page’s own list from its commands, and gives them back', () => {
    const added = changeScreenButtons(map(), lampPage, devices, (list) => [
      ...list,
      { label: 'Up', deviceId: lamp.id, command: 'Toggle' },
    ]);

    expect(added.devices?.[lamp.id]).toEqual({
      Select: { deviceId: lamp.id, command: 'Toggle' },
      screen_buttons: [
        { label: 'Toggle', deviceId: lamp.id, command: 'Toggle' },
        { label: 'Up', deviceId: lamp.id, command: 'Toggle' },
      ],
    });
    // Back to the device's commands: the page's key bindings stay, an empty page goes.
    expect(withScreenButtons(added, lampPage, null).devices).toEqual(map().devices);
    const bare = withScreenButtons(map(), { scope: 'device', deviceId: receiver.id }, []);
    expect(withScreenButtons(bare, { scope: 'device', deviceId: receiver.id }, null)).toEqual(
      map(),
    );
  });

  it('keeps an empty list of a device page: the Hub then shows an empty page', () => {
    const empty = changeScreenButtons(map(), lampPage, devices, () => []);

    expect(storedScreenButtons(empty, lampPage)).toEqual([]);
  });

  it('changes an activity’s list and leaves its keys and the map it was given alone', () => {
    const before = map();
    const after = changeScreenButtons(before, movie, devices, (list) => list.slice(1));

    expect(after.activities['1101']).toEqual({
      Mute: before.activities['1101']!['Mute'],
      screen_buttons: [before.activities['1101']!.screen_buttons![1]],
    });
    expect(before).toEqual(map());
  });

  it('reads each width as the Hub draws it (parse_btn_width())', () => {
    const half = ['half', 'HALF', '50', '50%', 50, 40, 79.9, 1];
    expect(half.map((width) => widthOf({ width }))).toEqual(Array(half.length).fill('50'));
    const third = ['third', '33', '33%', 33, 20, 25, 39, 2];
    expect(third.map((width) => widthOf({ width }))).toEqual(Array(third.length).fill('33'));
    const full = [undefined, '100', 'wide', 'Half-ish', 19, 80, 0, 3, Number.NaN];
    expect(full.map((width) => widthOf({ width }))).toEqual(Array(full.length).fill('100'));
  });

  it('counts every activity’s buttons and the favourites that are on, as one push sends them', () => {
    const slot: RemoteSlotMap = {
      activities: {
        '1': { screen_buttons: [{ label: 'A' }, null, { label: 'B' }] as ScreenButton[] },
        '2': { favoritesEnabled: true, favorites: [{ label: 'F' }] },
        '3': { favorites_enabled: true, favorites: [{ label: 'G' }], screen_buttons: [{}] },
        '4': { favorites: [{ label: 'off' }] },
        '5': { favoritesEnabled: false, favorites_enabled: true, favorites: [{ label: 'off' }] },
      } as RemoteSlotMap['activities'],
    };

    expect(slotScreenEntries(slot)).toBe(5);
    expect(slotScreenEntries({ activities: {} })).toBe(0);
  });

  it('starts a Home Assistant page as the remote shows it: the sliders first, by their labels', () => {
    const names = (device: Device) =>
      deviceScreenButtons(device).map(({ label, command }) => `${label}: ${command}`);
    const rest = ['Toggle: PowerToggle', 'Dim +: BrightnessUp'];
    const last = ['Scene: Scene', 'Colour: Colour'];
    expect(names(haLightsFixture)).toEqual(['Brightness: Brightness', ...rest, ...last]);

    // One that is no longer exported is a greyed row in its place.
    const kept = structuredClone(haLightsFixture);
    (kept.commands[2] as DeviceCommand).ha!.exported = false;
    expect(names(kept)).toEqual([...rest, 'Brightness: Brightness', ...last]);
  });

  it('shows a device page the first 255 commands, as the Hub sends them', () => {
    const big: Device = {
      id: '77',
      name: 'Big',
      type: 'IR',
      commands: Array.from({ length: 300 }, (_, i) => `Cmd${i}`),
    };

    expect(deviceScreenButtons(big)).toHaveLength(255);
  });
});

describe('the button editor', () => {
  it('keeps Icon only for a button that shows its command’s icon (#741)', () => {
    const stored: ScreenButton = { label: 'Power', deviceId: '3005', command: 'PowerOn' };
    const form = { ...screenButtonForm(stored, devices, ''), iconOnly: true };
    expect(screenButtonFromForm(form, stored, devices, 'Sleep', undefined, true)).toMatchObject({
      iconOnly: true,
    });
    expect(screenButtonFromForm(form, stored, devices, 'Sleep')).not.toHaveProperty('iconOnly');
    expect(
      screenButtonFromForm({ ...form, icon: 'power' }, stored, devices, 'Sleep'),
    ).toMatchObject({ icon: 'power', iconOnly: true });
  });

  it('sets a Home Assistant slider or select’s value from the form', () => {
    const lounge: Device = {
      id: '21',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [
        { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
        { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
      ],
    };
    const all = [...devices, lounge];
    const stored: ScreenButton = {
      label: 'Dim',
      deviceId: '21',
      command: 'Brightness',
      value: 0.4444,
    };
    const form = screenButtonForm(stored, all, '');
    expect(form.value).toBe('44.4');

    // Shown as stored: kept, not rounded to the field.
    expect(screenButtonFromForm({ ...form, label: 'Low' }, stored, all, 'Sleep')?.value).toBe(
      0.4444,
    );
    expect(screenButtonFromForm({ ...form, value: '75' }, stored, all, 'Sleep')?.value).toBe(0.75);
    expect(screenButtonFromForm({ ...form, value: '' }, stored, all, 'Sleep')).not.toHaveProperty(
      'value',
    );
    expect(
      screenButtonFromForm({ ...form, commandIndex: '1', value: 'TV' }, stored, all, 'Sleep'),
    ).toMatchObject({ command: 'Input', value: 'TV' });
    // A device page's button that names no device is the page's.
    const own: ScreenButton = { label: 'Dim', command: 'Brightness', value: 0.4 };
    const page = screenButtonForm(own, all, '21');
    expect(page.value).toBe('40');
    expect(screenButtonFromForm({ ...page, value: '10' }, own, all, 'Sleep', '21')?.value).toBe(
      0.1,
    );
  });

  it('keeps a fixed value with its command only', () => {
    const stored: ScreenButton = { label: 'Dim', deviceId: lamp.id, command: 'Toggle', value: 40 };
    const form = screenButtonForm(stored, devices, '');

    expect(screenButtonFromForm(form, stored, devices, 'Sleep')?.value).toBe(40);
    const other = { ...form, deviceId: receiver.id, commandIndex: '3' };
    expect(screenButtonFromForm(other, stored, devices, 'Sleep')).not.toHaveProperty('value');
    const step: ScreenButton = { label: 'Dim', deviceId: lamp.id, command: 'Toggle', by: -5 };
    expect(screenButtonFromForm(other, step, devices, 'Sleep')).not.toHaveProperty('by');
  });

  it('keeps the value of a device page’s button that names no device, the page’s', () => {
    const stored: ScreenButton = { label: 'Dim', command: 'Toggle', value: 40 };
    const form = { ...screenButtonForm(stored, devices, lamp.id), label: 'Dimmer' };

    expect(screenButtonFromForm(form, stored, devices, 'Sleep', lamp.id)?.value).toBe(40);
    // On an activity, such a button is on no device: there is nothing to keep it with.
    expect(screenButtonFromForm(form, stored, devices, 'Sleep')).not.toHaveProperty('value');
  });

  it('opens a button stored with targetDevice on its device, and keeps it there', () => {
    const stored: ScreenButton = {
      label: 'On',
      targetDevice: combined.id,
      command: 'PowerOn',
      value: 2,
    };
    const form = screenButtonForm(stored, devices, receiver.id);

    expect(form).toMatchObject({ deviceId: combined.id, commandIndex: '0' });
    expect(
      screenButtonFromForm({ ...form, label: 'Power' }, stored, devices, 'Sleep'),
    ).toMatchObject({ label: 'Power', deviceId: combined.id, command: 'PowerOn', value: 2 });
  });

  it('drops the value on the same name over the other transport', () => {
    const stored: ScreenButton = {
      label: 'On',
      deviceId: combined.id,
      command: 'PowerOn',
      commandId: 'b2',
      transport: 'http',
      value: 'HDMI 2',
    };
    const form = screenButtonForm(stored, devices, '');

    expect(screenButtonFromForm(form, stored, devices, 'Sleep')?.value).toBe('HDMI 2');
    expect(
      screenButtonFromForm({ ...form, commandIndex: '0' }, stored, devices, 'Sleep'),
    ).not.toHaveProperty('value');
  });

  it('starts a new button on the activity’s first device the Hub still has', () => {
    const activity = { ...movieActivity, deviceIds: ['gone', lamp.id] };

    expect(newButtonDevice('1101', [activity], devices)).toBe(lamp.id);
    expect(newButtonDevice('9', [activity], devices)).toBe(receiver.id);
    expect(newButtonDevice('1101', [activity], [])).toBe('');
  });

  it('opens a new button on the device’s first command, and a stored one as stored', () => {
    expect(screenButtonForm({}, devices, receiver.id)).toMatchObject({
      label: '',
      action: 'command',
      deviceId: receiver.id,
      commandIndex: '0',
      width: '100',
    });
    expect(
      screenButtonForm(
        { deviceId: combined.id, command: 'PowerOn', commandId: 'b2', width: 'third' },
        devices,
        receiver.id,
      ),
    ).toMatchObject({ deviceId: combined.id, commandIndex: '1', width: '33' });
    expect(screenButtonForm({ action: 'sleep_timer', minutes: 30 }, devices, '')).toMatchObject({
      action: 'sleep_timer',
      sleepMinutes: '30',
    });
  });

  it('saves the command picked by its place, keeping the icon and the long press', () => {
    const stored: ScreenButton = {
      label: 'Power',
      deviceId: receiver.id,
      command: 'PowerToggle',
      icon: 'power.png',
      width: 'half',
      longPress: { deviceId: receiver.id, command: 'Mute' },
    };
    const form = { ...screenButtonForm(stored, devices, ''), deviceId: combined.id };

    expect(
      screenButtonFromForm({ ...form, commandIndex: '1', confirm: true }, stored, devices, 'Sleep'),
    ).toEqual({
      label: 'Power',
      deviceId: combined.id,
      command: 'PowerOn',
      commandId: 'b2',
      transport: 'http',
      icon: 'power.png',
      // An unchanged width is written as it was stored.
      width: 'half',
      confirm: true,
      longPress: { deviceId: receiver.id, command: 'Mute' },
    });
  });

  it('names a button after its command when its label is empty, and cuts a long one', () => {
    const form = screenButtonForm({}, devices, lamp.id);

    expect(screenButtonFromForm(form, {}, devices, 'Sleep')?.label).toBe('Toggle');
    // A Home Assistant command by its label, as its device's page names it.
    const light = screenButtonForm({}, [haLightsFixture], haLightsFixture.id);
    expect(screenButtonFromForm(light, {}, [haLightsFixture], 'Sleep')).toMatchObject({
      label: 'Toggle',
      command: 'PowerToggle',
    });
    expect(
      screenButtonFromForm({ ...form, label: 'x'.repeat(40) }, {}, devices, 'Sleep')?.label,
    ).toHaveLength(32);
    // Cut by characters: an emoji across the cut is kept whole, never half of it.
    const label = screenButtonFromForm(
      { ...form, label: `${'x'.repeat(31)}😀abc` },
      {},
      devices,
      'Sleep',
    )?.label;
    expect(label).toBe(`${'x'.repeat(31)}😀`);
  });

  it('makes a sleep timer button without a device, its minutes kept between 0 and 240', () => {
    const stored: ScreenButton = { label: 'Mute', deviceId: receiver.id, command: 'Mute' };
    const form = {
      ...screenButtonForm(stored, devices, ''),
      label: '',
      action: 'sleep_timer' as const,
    };

    expect(screenButtonFromForm({ ...form, sleepMinutes: '' }, stored, devices, 'Sleep')).toEqual({
      label: 'Sleep',
      action: 'sleep_timer',
    });
    expect(
      screenButtonFromForm({ ...form, sleepMinutes: '500' }, stored, devices, 'Sleep'),
    ).toEqual({ label: 'Sleep', action: 'sleep_timer', minutes: 240 });
    expect(
      screenButtonFromForm({ ...form, sleepMinutes: '0' }, stored, devices, 'Sleep')?.minutes,
    ).toBe(0);
  });

  it('turns a sleep timer button back into a command', () => {
    const stored: ScreenButton = { label: 'Sleep', action: 'sleep_timer', minutes: 30 };
    const form = { ...screenButtonForm(stored, devices, lamp.id), action: 'command' as const };

    expect(screenButtonFromForm(form, stored, devices, 'Sleep')).toEqual({
      label: 'Sleep',
      deviceId: lamp.id,
      command: 'Toggle',
    });
  });

  it.each<[string, ScreenButton]>([
    ['starts an activity', { label: 'Movie', action: 'activity_start', activityId: '5' }],
    ['turns everything off', { label: 'Off', action: 'activity_stop' }],
    ['toggles a layer', { label: 'Layer', action: 'layer_toggle', layer: 'x' }],
    ['runs a script', { label: 'Lights', type: 'script', script: 'scene' }],
  ])('keeps an action the editor does not offer on a label edit: one that %s', (_, stored) => {
    const form = screenButtonForm(stored, devices, lamp.id);
    expect(form.action).toBe('kept');

    expect(screenButtonFromForm({ ...form, label: 'New' }, stored, devices, 'Sleep')).toEqual({
      ...stored,
      label: 'New',
    });
    expect(screenButtonFromForm({ ...form, label: '' }, stored, devices, 'Sleep')?.label).toBe(
      stored.label,
    );
  });

  it('drops every field of the stored action when it becomes a command', () => {
    const stored: ScreenButton = {
      label: 'Layer',
      action: 'layer_toggle',
      layer: 'x',
      activityId: '5',
      targetActivity: '5',
      on: { deviceId: lamp.id, command: 'Toggle' },
      off: { deviceId: lamp.id, command: 'Toggle' },
      script: 'scene',
    };
    const form = { ...screenButtonForm(stored, devices, lamp.id), action: 'command' as const };

    expect(screenButtonFromForm(form, stored, devices, 'Sleep')).toEqual({
      label: 'Layer',
      deviceId: lamp.id,
      command: 'Toggle',
    });
  });

  it('saves nothing for a device without commands or a device the Hub no longer has', () => {
    const empty: Device = { id: '9', name: 'Empty', type: 'IR', commands: [] };
    const form = screenButtonForm({}, [empty], '9');

    expect(form.commandIndex).toBe('');
    expect(screenButtonFromForm(form, {}, [empty], 'Sleep')).toBeNull();
    expect(
      screenButtonFromForm({ ...form, deviceId: 'gone', commandIndex: '0' }, {}, devices, 'Sleep'),
    ).toBeNull();
  });

  it('stores the icon chosen, and no icon-only without an icon', () => {
    const stored: ScreenButton = { label: 'Mute', deviceId: receiver.id, command: 'Mute' };
    const form = screenButtonForm(stored, devices, '');
    expect(form.icon).toBe('');

    expect(screenButtonFromForm({ ...form, icon: 'mute.png' }, stored, devices, 'Sleep')).toEqual({
      ...stored,
      icon: 'mute.png',
    });
    expect(
      screenButtonFromForm(
        { ...form, iconOnly: true },
        { ...stored, icon: 'mute.png' },
        devices,
        'Sleep',
      ),
    ).toEqual(stored);
  });

  it('drops the width, icon-only and confirmation once they are turned off', () => {
    const stored: ScreenButton = {
      label: 'Mute',
      deviceId: receiver.id,
      command: 'Mute',
      width: '33',
      iconOnly: true,
      confirm: true,
    };
    const form = {
      ...screenButtonForm(stored, devices, ''),
      width: '100' as const,
      iconOnly: false,
      confirm: false,
    };

    expect(screenButtonFromForm(form, stored, devices, 'Sleep')).toEqual({
      label: 'Mute',
      deviceId: receiver.id,
      command: 'Mute',
    });
    expect(screenButtonFromForm({ ...form, width: '50' }, stored, devices, 'Sleep')?.width).toBe(
      '50',
    );
  });
});

describe('favourites', () => {
  const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: '1101' };

  it('keeps an activity’s favourites in their own list, apart from its on-screen buttons', () => {
    const fav: ScreenButton = { label: 'Toggle', deviceId: lamp.id, command: 'Toggle' };
    const next = withScreenButtons(map(), favorites, [fav]);

    expect(next.activities['1101']?.['favorites']).toEqual([fav]);
    expect(next.activities['1101']?.screen_buttons).toEqual(movieButtons());
    expect(storedScreenButtons(next, favorites)).toEqual([fav]);
    expect(storedScreenButtons(map(), favorites)).toEqual([]);
    expect(MAX_SCREEN_BUTTONS.favorites).toBe(48);
  });

  it('turns the grid on with the first favourite only, as the Hub sends none while it is off', () => {
    const fav: ScreenButton = { label: 'Toggle', deviceId: lamp.id, command: 'Toggle' };
    const first = withScreenButtons(map(), favorites, [fav]);
    expect(favoritesOption(first, '1101', 'enabled')).toBe(true);

    // Turned off on purpose, the grid stays off when more are added or one is removed.
    const off = withFavoritesOption(first, '1101', 'enabled', false);
    expect(favoritesOption(withScreenButtons(off, favorites, [fav, fav]), '1101', 'enabled')).toBe(
      false,
    );
    expect(favoritesOption(withScreenButtons(off, favorites, []), '1101', 'enabled')).toBe(false);
    // An on-screen button leaves the grid alone.
    expect(favoritesOption(withScreenButtons(map(), movie, []), '1101', 'enabled')).toBe(false);
  });

  it('keeps the fallback entry when a list fills a second activity', () => {
    // 1101 is the only activity, so the Hub falls back to it; filling 1102 writes it out as -1.
    const fav: ScreenButton = { label: 'Toggle', deviceId: lamp.id, command: 'Toggle' };
    for (const at of [
      { scope: 'favorites', activityId: '1102' },
      { scope: 'activity', activityId: '1102' },
    ] as const) {
      const next = withScreenButtons(map(), at, [fav]);
      expect(next.activities['-1']).toEqual({
        Mute: { action: 'device_cmd', deviceId: receiver.id, command: 'Mute' },
      });
      expect(storedScreenButtons(next, at)).toEqual([fav]);
    }
  });

  it('reads the grid’s switches as the remote shows them, and writes them as the editor does', () => {
    const older = {
      activities: { '1101': { favorites_enabled: true, favorites_icon_only: true } },
    } as unknown as RemoteSlotMap;
    // The remote shows the grid by favoritesEnabled alone; icons only goes with each favourite,
    // where the first name present decides.
    expect(favoritesOption(older, '1101', 'enabled')).toBe(false);
    expect(favoritesOption(older, '1101', 'iconOnly')).toBe(true);
    const both = {
      activities: { '1101': { favoritesIconOnly: false, favorites_icon_only: true } },
    } as unknown as RemoteSlotMap;
    expect(favoritesOption(both, '1101', 'iconOnly')).toBe(false);

    const off = withFavoritesOption(older, '1101', 'enabled', false);
    expect(off.activities['1101']).toEqual({ favorites_icon_only: true });
    const on = withFavoritesOption(map(), '1101', 'iconOnly', true);
    expect(on.activities['1101']).toMatchObject({ favoritesIconOnly: true });
    expect(favoritesOption(on, '1101', 'enabled')).toBe(false);
  });
});

describe('a map as the Hub answers it', () => {
  const map: RemoteSlotMap = structuredClone(rfMappingFixture);

  it('reads the screen buttons of an activity and of a device page, with how they are drawn', () => {
    expect(storedScreenButtons(map, { scope: 'activity', activityId: '100' })).toEqual(
      rfMappingFixture.activities['100'].screen_buttons,
    );
    expect(storedScreenButtons(map, { scope: 'device', deviceId: '1' })?.[0]).toMatchObject({
      icon: 'guide.png',
      iconOnly: true,
    });
    // The key map of the page holds its keys; the list is not a key.
    expect(
      keyMapOf(map, { scope: 'device', activityId: '', deviceId: '1', layer: '' })['Select'],
    ).toEqual({
      deviceId: '1',
      command: 'Ok',
    });
  });

  it('gives a device page its commands back without touching its keys', () => {
    const next = withScreenButtons(map, { scope: 'device', deviceId: '1' }, null);
    expect(next.devices?.['1']).toEqual({ Select: { deviceId: '1', command: 'Ok' } });
  });

  it('starts a new one on a command its picker offers', () => {
    const lamp: Device = {
      id: '30',
      name: 'Lamp',
      type: 'HomeAssistant',
      commands: [
        { name: 'BrightnessUp', ha: { key: 'bright_up' } },
        { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
      ],
    };
    expect(screenButtonForm({ type: 'command' }, [lamp], '30').commandIndex).toBe('1');
  });
});
