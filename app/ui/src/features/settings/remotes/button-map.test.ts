import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Activity, Device, RemoteSlotMap } from '../../../lib/services/types';
import {
  buildAction,
  emptyButtonMap,
  formFor,
  isValidLayerName,
  NOTHING,
  sameAction,
  storedAction,
  summarizeBinding,
  withLayer,
  withoutLayer,
  withRenamedLayer,
  withScreenItem,
  withMinutes,
  withStage,
  type ActionForm,
} from './button-map';

const devices: Device[] = [
  {
    id: '1',
    name: 'TV',
    commands: [{ id: '7', name: 'Mute', transport: 'ir' }, 'PowerOff'],
  } as Device,
];
const activities = [
  { id: '-1', name: 'PowerOff' },
  { id: '100', name: 'Watch TV' },
] as Activity[];
const form = (fields: Partial<ActionForm>): ActionForm => ({
  ...formFor({}, 'short', devices, activities),
  ...fields,
});
const emptyMap = (): RemoteSlotMap => ({ activities: {}, devices: {}, layers: {} });
const names = { activities, devices };

describe('button-map', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('takes the layer names the Hub takes, and adds and removes layers', () => {
    expect(['kodi', 'tv_2', 'a-b'].every(isValidLayerName)).toBe(true);
    expect(['', '42', 'a b', 'x'.repeat(24)].some(isValidLayerName)).toBe(false);
    const map = withLayer(
      { ...emptyMap(), layers: { gaming: { Select: { command: 'Ok' } } } },
      'kodi',
    );
    expect(withLayer(map, 'gaming').layers?.['gaming']).toEqual({ Select: { command: 'Ok' } });
    expect(Object.keys(withoutLayer(map, 'gaming').layers ?? {})).toEqual(['kodi']);
  });

  it('renames a layer in its place, and the keys that toggle it follow', () => {
    const toggle = (layer: string) => ({ action: 'layer_toggle', layer });
    const map = {
      activities: {
        '100': {
          Red: toggle('kodi'),
          Blue: { ...toggle('tv'), longPress: toggle('kodi') },
          screen_buttons: [{ label: 'Kodi', ...toggle('kodi') }],
        },
      },
      devices: { '7': { Green: toggle('kodi') } },
      layers: { tv: {}, kodi: { Yellow: toggle('kodi') }, music: {} },
    } as unknown as RemoteSlotMap;
    const before = structuredClone(map);

    const next = withRenamedLayer(map, 'kodi', 'media');
    expect(Object.keys(next.layers ?? {})).toEqual(['tv', 'media', 'music']);
    expect(next.activities['100']).toEqual({
      Red: toggle('media'),
      Blue: { ...toggle('tv'), longPress: toggle('media') },
      screen_buttons: [{ label: 'Kodi', ...toggle('media') }],
    });
    expect(next.devices).toEqual({ '7': { Green: toggle('media') } });
    expect(next.layers?.['media']).toEqual({ Yellow: toggle('media') });
    expect(map).toEqual(before);
  });

  it('starts the form from the first device, its first command and the first startable activity', () => {
    expect(formFor({}, 'short', devices, activities)).toMatchObject({
      action: 'none',
      deviceId: '1',
      commandIndex: '0',
      activityId: '100',
    });
    const draft = { longPress: { type: 'layer_toggle', layer: 'kodi' }, longPressMs: 700 };
    expect(formFor(draft, 'longPress', devices, activities)).toMatchObject({
      action: 'layer_toggle',
      layer: 'kodi',
      longMs: '700',
    });
  });

  it('picks one of two same-named commands by its id, and builds the one picked', () => {
    const combined = [
      {
        id: '3',
        name: 'Projector',
        commands: [
          { id: 'c1', name: 'PowerOn', transport: 'plugin', plugin: 'epson' },
          { id: 'c2', name: 'PowerOn', transport: 'ir' },
        ],
      } as Device,
    ];
    const ir = { action: 'device_cmd', deviceId: '3', command: 'PowerOn', commandId: 'c2' };
    const picked = formFor(ir, 'short', combined, activities);
    expect(picked.commandIndex).toBe('1');
    expect(buildAction(picked, { devices: combined, existing: ir })).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '3',
      command: 'PowerOn',
      commandId: 'c2',
      transport: 'ir',
    });
    // Without an id, the transport picks it.
    expect(
      formFor({ ...ir, commandId: undefined, transport: 'ir' }, 'short', combined, activities),
    ).toMatchObject({ commandIndex: '1' });
  });

  it('reads the older action names hub_rf still runs as the kinds they are', () => {
    const start = { type: 'change_activity', targetActivity: '100' };
    expect(formFor(start, 'short', devices, activities)).toMatchObject({
      action: 'activity_start',
      activityId: '100',
    });
    expect(
      formFor({ type: 'command', action: 'poweroff' }, 'short', devices, activities).action,
    ).toBe('activity_stop');
  });

  it('keeps a stage as stored while its action is untouched', () => {
    const stored = { action: 'device_cmd', deviceId: '1', command: 'Mute', confirm: true };
    const draft = { ...stored, longPress: { action: 'help' }, longPressMs: 700 };
    const untouched = formFor(draft, 'short', devices, activities);
    expect(sameAction(untouched, { ...untouched, confirm: false, longMs: '800' })).toBe(true);
    expect(sameAction(untouched, { ...untouched, commandIndex: '1' })).toBe(false);
    expect(storedAction(draft)).toEqual({ action: 'device_cmd', deviceId: '1', command: 'Mute' });
  });

  it('builds the action of a stage', () => {
    const existing = null;
    expect(buildAction(form({ action: 'command' }), { devices, existing })).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '1',
      command: 'Mute',
      commandId: '7',
      transport: 'ir',
    });
    expect(buildAction(form({ action: 'activity_start' }), { devices, existing })).toEqual({
      type: 'activity_start',
      action: 'activity_start',
      activityId: '100',
    });
    expect(
      buildAction(form({ action: 'sleep_timer', sleepMinutes: '30' }), { devices, existing }),
    ).toEqual({ type: 'sleep_timer', action: 'sleep_timer', minutes: 30 });
    // A script binding comes from elsewhere: the editor keeps it as it is.
    const script = { type: 'script', script: 'lights.sh' };
    expect(buildAction(form({ action: 'script' }), { devices, existing: script })).toEqual(script);
  });

  it('reads the sleep minutes a number field gives, typed, emptied or out of range', () => {
    const sleep = (sleepMinutes: string | number) =>
      buildAction(form({ action: 'sleep_timer', sleepMinutes }), { devices, existing: null });

    // A number field binds a number, and `null` once emptied.
    expect(sleep(45)).toMatchObject({ minutes: 45 });
    expect(sleep(null as unknown as number)).toEqual({
      type: 'sleep_timer',
      action: 'sleep_timer',
    });
    expect(sleep('')).not.toHaveProperty('minutes');
    expect(sleep(0)).toMatchObject({ minutes: 0 });
    expect(sleep(500)).toMatchObject({ minutes: 240 });
    expect(sleep(-3)).toMatchObject({ minutes: 0 });
    expect(withMinutes(12.6)).toEqual({ minutes: 13 });
  });

  it('stores None as nothing only where a default would apply otherwise', () => {
    const none = form({ action: 'none' });
    expect(buildAction(none, { devices, existing: null })).toBeNull();
    expect(buildAction(none, { devices, existing: null, ignoreDefault: true })).toEqual(NOTHING);
  });

  it('keeps the fixed value of a binding that still names the same command', () => {
    // docs/API.md 12.4: a value on another command is kept as stored, which the Hub ignores
    const existing = {
      type: 'command',
      action: 'device_cmd',
      deviceId: '1',
      command: 'Mute',
      value: 'HDMI 2',
    };
    expect(buildAction(form({ action: 'command' }), { devices, existing })).toMatchObject({
      deviceId: '1',
      command: 'Mute',
      value: 'HDMI 2',
    });
    // the round trip of the editor: the form read from the binding builds it back with its value
    const opened = formFor(existing, 'short', devices, activities);
    expect(buildAction(opened, { devices, existing })).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '1',
      command: 'Mute',
      commandId: '7',
      transport: 'ir',
      value: 'HDMI 2',
    });
    // a binding stored by the Bluetooth remote names the device targetDevice: the same binding
    const bt = { action: 'device_cmd', targetDevice: '1', command: 'Mute', value: 0.4 };
    expect(buildAction(form({ action: 'command' }), { devices, existing: bt })).toMatchObject({
      value: 0.4,
    });
    // another command: the value was the old command's
    const other = buildAction(form({ action: 'command', commandIndex: '1' }), {
      devices,
      existing,
    });
    expect(other).toMatchObject({ command: 'PowerOff' });
    expect(other).not.toHaveProperty('value');
    const layer = {
      type: 'layer_toggle',
      on: { deviceId: '1', command: 'Mute', value: 'HDMI 1' },
      off: { deviceId: '1', command: 'Mute', value: 'HDMI 2' },
    };
    const built = buildAction(
      form({
        action: 'layer_toggle',
        layerOnDevice: '1',
        layerOnCommand: 'Mute',
        layerOffDevice: '1',
        layerOffCommand: 'PowerOff',
      }),
      { devices, existing: layer },
    );
    expect(built?.on).toEqual({ deviceId: '1', command: 'Mute', value: 'HDMI 1' });
    expect(built?.off).toEqual({ deviceId: '1', command: 'PowerOff' });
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
    const existing = {
      type: 'command',
      action: 'device_cmd',
      deviceId: '21',
      command: 'Brightness',
      value: 0.3333,
    };
    const opened = formFor(existing, 'short', all, activities);
    expect(opened.value).toBe('33.3');
    // untouched, the stored value is saved as it is, not rounded to the field
    expect(buildAction(opened, { devices: all, existing })).toMatchObject({ value: 0.3333 });
    expect(buildAction({ ...opened, value: '60' }, { devices: all, existing })).toMatchObject({
      command: 'Brightness',
      value: 0.6,
    });
    expect(buildAction({ ...opened, value: '' }, { devices: all, existing })).not.toHaveProperty(
      'value',
    );
    // another command takes the field's value only
    expect(
      buildAction({ ...opened, commandIndex: '1', value: 'HDMI 2' }, { devices: all, existing }),
    ).toMatchObject({ command: 'Input', value: 'HDMI 2' });
    expect(
      buildAction({ ...opened, commandIndex: '1', value: '' }, { devices: all, existing }),
    ).not.toHaveProperty('value');
    // a new key
    expect(
      buildAction(form({ action: 'command', deviceId: '21', commandIndex: '0', value: '25' }), {
        devices: all,
        existing: null,
      }),
    ).toMatchObject({ deviceId: '21', command: 'Brightness', value: 0.25 });
    // the commands a layer turns on and off
    const layer = {
      type: 'layer_toggle',
      on: { deviceId: '21', command: 'Input', value: 'TV' },
      off: { deviceId: '21', command: 'Brightness', value: 0.5 },
    };
    const layerForm = formFor(layer, 'short', all, activities);
    expect(layerForm).toMatchObject({ layerOnValue: 'TV', layerOffValue: '50' });
    const built = buildAction(
      { ...layerForm, layerOnValue: 'HDMI 2', layerOffValue: '' },
      {
        devices: all,
        existing: layer,
      },
    );
    expect(built?.on).toEqual({ deviceId: '21', command: 'Input', value: 'HDMI 2' });
    expect(built?.off).toEqual({ deviceId: '21', command: 'Brightness' });
  });

  it('keeps the value only on the same command of a name on two transports', () => {
    // a combined device: Input on infrared and on Home Assistant (docs/API.md 3.10, 12.3)
    const combined = [
      {
        id: '4',
        name: 'Receiver',
        commands: [
          { id: '1', name: 'Input', transport: 'ir' },
          { id: '2', name: 'Input', transport: 'ha' },
        ],
      } as Device,
    ];
    const existing = {
      type: 'command',
      action: 'device_cmd',
      deviceId: '4',
      command: 'Input',
      commandId: '2',
      transport: 'ha',
      value: 'HDMI 2',
    };
    const opened = formFor(existing, 'short', combined, activities);
    expect(opened.commandIndex).toBe('1');
    expect(buildAction(opened, { devices: combined, existing })).toMatchObject({
      commandId: '2',
      transport: 'ha',
      value: 'HDMI 2',
    });
    const ir = buildAction({ ...opened, commandIndex: '0' }, { devices: combined, existing });
    expect(ir).toMatchObject({ command: 'Input', commandId: '1', transport: 'ir' });
    expect(ir).not.toHaveProperty('value');
  });

  it('sets one stage and keeps the others, with the key timings the Hub takes', () => {
    const stop = { type: 'activity_stop', action: 'activity_stop' };
    const draft = { command: 'Mute', longPress: stop, longPressMs: 600 };

    const pressed = withStage(
      draft,
      'short',
      { command: 'PowerOff' },
      form({ confirm: true, longMs: '600' }),
      false,
    );
    expect(pressed).toEqual({
      command: 'PowerOff',
      confirm: true,
      longPress: stop,
      longPressMs: 600,
    });
    // A remote without a screen cannot ask for the second press.
    expect(
      withStage(draft, 'short', { command: 'PowerOff' }, form({ confirm: true }), true),
    ).toEqual({
      command: 'PowerOff',
      longPress: stop,
    });
    // Out of 150 to 800 ms: no window of its own.
    const unbound = withStage(
      draft,
      'longPress',
      null,
      form({ longMs: '600', doubleMs: '900' }),
      false,
    );
    expect(unbound).toEqual({ command: 'Mute', longPressMs: 600 });
  });

  it('sets the long and double press of a screen button and keeps its tap', () => {
    const map: RemoteSlotMap = {
      ...emptyMap(),
      activities: {
        '100': { screen_buttons: [{ label: 'Netflix', command: 'Netflix', doublePressMs: 300 }] },
      },
    };
    const next = withScreenItem(map, '100', 'screen_buttons', 0, {
      longPress: { command: 'Home' },
    });
    expect(next.activities['100']?.screen_buttons).toEqual([
      { label: 'Netflix', command: 'Netflix', longPress: { command: 'Home' } },
    ]);
  });

  it('sums up a binding with its long and double press', () => {
    expect(summarizeBinding(undefined, names)).toBe('Unmapped');
    expect(
      summarizeBinding(
        {
          type: 'activity_start',
          activityId: '100',
          doublePress: { type: 'layer_toggle', layer: 'kodi' },
        },
        names,
      ),
    ).toBe('Start activity: Watch TV · Double press: Toggle key layer (kodi)');
    // A command names its device.
    expect(summarizeBinding({ action: 'device_cmd', deviceId: '1', command: 'Mute' }, names)).toBe(
      'TV › Mute',
    );
    // "+" and "-" of one slider differ by their step, which another command ignores.
    const lamp: Device = {
      id: '30',
      name: 'Lamp',
      type: 'HomeAssistant',
      commands: [{ name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } }],
    };
    const dim = { action: 'device_cmd', deviceId: '30', command: 'Brightness', by: 5 };
    const all = { activities, devices: [...devices, lamp] };
    expect(summarizeBinding({ ...dim, longPress: { ...dim, by: -5 } }, all)).toBe(
      'Lamp › Brightness +5 % · Long press: Lamp › Brightness -5 %',
    );
    expect(summarizeBinding({ ...dim, deviceId: '1', command: 'Mute' }, all)).toBe('TV › Mute');
  });
});

describe('emptyButtonMap', () => {
  it('ignores empty containers but preserves configured and legacy maps', () => {
    expect(
      emptyButtonMap({
        remote: 'Harmony Companion',
        activities: { '4': { screen_buttons: [], favorites: [] } },
        devices: {},
        layers: {},
      }),
    ).toBe(true);
    for (const map of [
      { activities: { '4': { screen_buttons: [{ label: 'Home' }] } } },
      { devices: { '1': { Power: {} } } },
      { layers: { tv: { Mute: {} } } },
      { '4': { Home: {} } },
      { activities: { '1': null } },
      { activities: { '1': '' } },
      { activities: { '1': { screen_buttons: { length: 0 } } } },
    ]) {
      expect(emptyButtonMap({ activities: {}, ...map } as RemoteSlotMap)).toBe(false);
    }
  });

  it('counts the screen options as nothing for a remote without a screen', () => {
    const map = {
      activities: { '4': { numpadFirst: true, startPage: 'favorites', favoritesEnabled: true } },
    };
    expect(emptyButtonMap(map as unknown as RemoteSlotMap, true)).toBe(true);
    expect(emptyButtonMap(map as unknown as RemoteSlotMap)).toBe(false);
  });

  it('keeps the step of a slider the catalog does not mark now, when the key is saved', () => {
    const lamp: Device = {
      id: '30',
      name: 'Lamp',
      type: 'HomeAssistant',
      commands: [{ name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } }],
    };
    const existing = { action: 'device_cmd', deviceId: '30', command: 'Brightness', by: -5 };
    const opened = formFor(existing, 'short', [lamp], []);
    expect(buildAction(opened, { devices: [lamp], existing })).toMatchObject({ by: -5 });
    // A command that is no slider keeps what was stored too, which the Hub ignores.
    const plain = { ...lamp, commands: [{ name: 'Brightness', ha: { key: 'brightness' } }] };
    const same = formFor(existing, 'short', [plain], []);
    expect(buildAction(same, { devices: [plain], existing })).toMatchObject({ by: -5 });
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
    expect(formFor({}, 'short', [lamp], []).commandIndex).toBe('1');
    expect(formFor({}, 'short', [{ ...lamp, commands: [] }], []).commandIndex).toBe('');
  });
});
