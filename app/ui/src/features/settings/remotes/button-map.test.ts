import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Activity, Device, RemoteSlotMap } from '../../../lib/services/types';
import {
  buildAction,
  formFor,
  isValidLayerName,
  remoteKeys,
  summarizeBinding,
  withBinding,
  withLayer,
  withoutLayer,
  withScreenItem,
  withStage,
  type ActionForm,
  type MapContext,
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
const inActivity: MapContext = { scope: 'activity', activityId: '100', deviceId: '', layer: '' };

describe('button-map', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('lists the B25 keys, the Harmony keys, and gestures for a screen remote', () => {
    expect(remoteKeys(true, true)).toContain('netflix');
    expect(remoteKeys(false, true)).not.toContain('SwipeUp');
    expect(remoteKeys(false, false)).toContain('SwipeUp');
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

  it('starts the form from the first device, its first command and the first startable activity', () => {
    expect(formFor({}, 'short', devices, activities)).toMatchObject({
      action: 'none',
      deviceId: '1',
      command: 'Mute',
      activityId: '100',
    });
    const draft = { longPress: { type: 'layer_toggle', layer: 'kodi' }, longPressMs: 700 };
    expect(formFor(draft, 'longPress', devices, activities)).toMatchObject({
      action: 'layer_toggle',
      layer: 'kodi',
      longMs: '700',
    });
  });

  it('builds the action of a stage, with the names the B25 map uses', () => {
    const existing = null;
    expect(
      buildAction(form({ action: 'command' }), { bluetooth: false, devices, existing }),
    ).toEqual({
      type: 'command',
      action: 'device_cmd',
      deviceId: '1',
      command: 'Mute',
      commandId: '7',
      transport: 'ir',
    });
    expect(
      buildAction(form({ action: 'activity_start' }), { bluetooth: true, devices, existing }),
    ).toEqual({
      type: 'activity_start',
      action: 'activity_start',
      activityId: '100',
      targetActivity: '100',
    });
    expect(
      buildAction(form({ action: 'sleep_timer', sleepMinutes: '30' }), {
        bluetooth: false,
        devices,
        existing,
      }),
    ).toEqual({ type: 'sleep_timer', action: 'sleep_timer', minutes: 30 });
    // A script binding comes from elsewhere: the editor keeps it as it is.
    const script = { type: 'script', script: 'lights.sh' };
    expect(
      buildAction(form({ action: 'script' }), { bluetooth: false, devices, existing: script }),
    ).toEqual(script);
  });

  it('keeps the fixed value of a binding that still names the same command', () => {
    // docs/API.md 12.4: a Home Assistant slider or select carries a value no editor sets yet
    const existing = {
      type: 'command',
      action: 'device_cmd',
      deviceId: '1',
      command: 'Mute',
      value: 'HDMI 2',
    };
    expect(
      buildAction(form({ action: 'command' }), { bluetooth: false, devices, existing }),
    ).toMatchObject({ deviceId: '1', command: 'Mute', value: 'HDMI 2' });
    // the Bluetooth remote names the device targetDevice: the same binding
    const bt = { action: 'device_cmd', targetDevice: '1', command: 'Mute', value: 0.4 };
    expect(
      buildAction(form({ action: 'command' }), { bluetooth: true, devices, existing: bt }),
    ).toMatchObject({ value: 0.4 });
    // another command: the value was the old command's
    const other = buildAction(form({ action: 'command', command: 'PowerOff' }), {
      bluetooth: false,
      devices,
      existing,
    });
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
      { bluetooth: false, devices, existing: layer },
    );
    expect(built?.on).toEqual({ deviceId: '1', command: 'Mute', value: 'HDMI 1' });
    expect(built?.off).toEqual({ deviceId: '1', command: 'PowerOff' });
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

  it('binds and unbinds a key in its activity, device or layer', () => {
    const bound = withBinding(emptyMap(), inActivity, 'Select', { command: 'Ok' });
    expect(bound.activities['100']).toEqual({ Select: { command: 'Ok' } });
    expect(withBinding(bound, inActivity, 'Select', {}).activities['100']).toEqual({});
    const onDevice = withBinding(
      emptyMap(),
      { ...inActivity, scope: 'device', deviceId: '1' },
      'Back',
      {
        command: 'Back',
      },
    );
    expect(onDevice.devices?.['1']).toEqual({ Back: { command: 'Back' } });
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
    expect(summarizeBinding(undefined, activities)).toBe('Unmapped');
    expect(
      summarizeBinding(
        {
          type: 'activity_start',
          activityId: '100',
          doublePress: { type: 'layer_toggle', layer: 'kodi' },
        },
        activities,
      ),
    ).toBe('Start activity: Watch TV · Double press: Toggle key layer (kodi)');
  });
});
