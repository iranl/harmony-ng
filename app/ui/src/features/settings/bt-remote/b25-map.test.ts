import { describe, expect, it } from 'vitest';
import type { BtRemoteMap, Device } from '../../../lib/services/types';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import {
  autoMap,
  bindingKind,
  bindingOf,
  boundCommand,
  deviceBinding,
  keyBinding,
  keyState,
  sentCommand,
  withBinding,
  withLayerSlot,
  withoutBindings,
} from './b25-map';

const [tv, player, , receiver] = inventoryFixture.devices as Device[];

const map: BtRemoteMap = {
  remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:66' },
  activities: {
    '-1': {
      power: { action: 'activity_stop' },
      home: { type: 'device_cmd', targetDevice: '2002', command: 'Home' },
    },
    '10': { vol_up: { action: 'passthrough_bt', command: 'KEY_VOLUMEUP' } },
  },
  version: 2,
};

describe('bindings', () => {
  it('reads the action under its current or its older field', () => {
    expect(bindingKind(undefined)).toBe('unmapped');
    expect(bindingKind(bindingOf(map, '-1', 'power'))).toBe('activity_stop');
    expect(bindingKind(bindingOf(map, '-1', 'home'))).toBe('device_cmd');
    expect(bindingKind(bindingOf(map, '10', 'vol_up'))).toBe('other');
  });

  it('says a key of an activity falls back to the default context', () => {
    expect(keyState(map, '10', 'vol_up')).toBe('mapped');
    expect(keyState(map, '10', 'power')).toBe('inherited');
    expect(keyState(map, '-1', 'power')).toBe('mapped');
    expect(keyState(map, '-1', 'mute')).toBe('unmapped');
  });

  it('binds a plain command by name, a combined one with its id, transport and plugin', () => {
    expect(deviceBinding('2001', { name: 'PowerOn' })).toEqual({
      action: 'device_cmd',
      deviceId: '2001',
      command: 'PowerOn',
    });
    expect(
      deviceBinding('2004', { id: 'c_2', name: 'Play', transport: 'plugin', plugin: 'kodi' }),
    ).toEqual({
      action: 'device_cmd',
      deviceId: '2004',
      command: 'Play',
      commandId: 'c_2',
      transport: 'plugin',
      plugin: 'kodi',
    });
  });

  it('keeps a fixed value only when the key still names the same device and command', () => {
    // docs/API.md 12.4: a re-applied key keeps the value; on a combined device only the same one
    // of a repeated name (commandIndex), and another command or device drops it.
    const tcpPlay = { action: 'device_cmd', deviceId: '2004', command: 'Play', value: 40 };
    expect(keyBinding(receiver, 0, tcpPlay)).toEqual({
      action: 'device_cmd',
      deviceId: '2004',
      command: 'Play',
      commandId: 'c_00000001',
      transport: 'tcp',
      value: 40,
    });
    expect(keyBinding(receiver, 1, tcpPlay)).not.toHaveProperty('value');
    const irPlay = { ...tcpPlay, commandId: 'c_00000002', transport: 'ir', value: 'Movie' };
    expect(keyBinding(receiver, 1, irPlay).value).toBe('Movie');
    expect(keyBinding(receiver, 0, irPlay)).not.toHaveProperty('value');
    const otherDevice = { ...tcpPlay, deviceId: '2001', commandId: 'c_00000001' };
    expect(keyBinding(receiver, 0, otherDevice)).not.toHaveProperty('value');
    expect(keyBinding(receiver, 0, undefined)).not.toHaveProperty('value');
  });

  it('takes the key sheet’s value for a Home Assistant slider or select', () => {
    const lounge: Device = {
      id: '21',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [
        { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
        { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
      ],
    };
    const devices = [lounge];
    const prev = { action: 'device_cmd', deviceId: '21', command: 'Brightness', value: 0.3333 };
    expect(keyBinding(lounge, 0, prev, { text: '33.3', devices }).value).toBe(0.3333);
    expect(keyBinding(lounge, 0, prev, { text: '50', devices }).value).toBe(0.5);
    expect(keyBinding(lounge, 0, prev, { text: '', devices })).not.toHaveProperty('value');
    expect(keyBinding(lounge, 1, prev, { text: 'HDMI 2', devices })).toEqual({
      action: 'device_cmd',
      deviceId: '21',
      command: 'Input',
      value: 'HDMI 2',
    });
    expect(keyBinding(lounge, 1, undefined, { text: '', devices })).not.toHaveProperty('value');
  });

  it('finds the bound command by id first, then by name', () => {
    expect(boundCommand(receiver, { command: 'Play', commandId: 'c_00000002' })).toBe(1);
    expect(boundCommand(receiver, { command: 'Play' })).toBe(0);
    expect(boundCommand(tv, { command: 'Gone' })).toBe(-1);
  });

  it('binds and unbinds without changing the map it was given', () => {
    const bound = withBinding(map, '10', 'mute', { action: 'activity_stop' });
    expect(bound.activities?.['10']).toEqual({
      vol_up: { action: 'passthrough_bt', command: 'KEY_VOLUMEUP' },
      mute: { action: 'activity_stop' },
    });
    expect(map.activities?.['10']?.mute).toBeUndefined();

    const unbound = withBinding(bound, '-1', 'power', null);
    expect(unbound.activities?.['-1']).toEqual({ home: map.activities!['-1'].home });
    expect(unbound.version).toBe(2);
    expect(withBinding({}, '12', 'red', { action: 'activity_stop' }).activities).toEqual({
      '12': { red: { action: 'activity_stop' } },
    });
  });

  it('clears every context and keeps the remote', () => {
    expect(withoutBindings(map)).toEqual({ remote: map.remote, activities: {}, version: 2 });
  });
});

describe('key layers', () => {
  const layered: BtRemoteMap = {
    ...map,
    layers: {
      '10': { up: { action: 'device_cmd', deviceId: '2001', command: 'Up' }, red: {}, blue: null },
      kodi: { power: { type: 'none', action: 'none' } },
    },
  };

  it('reads a key of a layer, {} and null included: they do nothing there', () => {
    expect(bindingKind(bindingOf(layered, '10', 'up', 'layers'))).toBe('device_cmd');
    expect(bindingKind(bindingOf(layered, '10', 'red', 'layers'))).toBe('none');
    expect(bindingKind(bindingOf(layered, '10', 'blue', 'layers'))).toBe('none');
    expect(bindingKind(bindingOf(layered, 'kodi', 'power', 'layers'))).toBe('none');
    expect(bindingOf(layered, '10', 'vol_up', 'layers')).toBeUndefined();
    expect(bindingKind({ action: 'layer_toggle', layer: 'kodi' })).toBe('layer_toggle');
  });

  it("leaves a key its layer does not bind to the activity, not to the default's entry", () => {
    expect(keyState(layered, '10', 'blue', 'layers')).toBe('mapped');
    expect(keyState(layered, '10', 'power', 'layers')).toBe('activity');
    expect(keyState(layered, 'gone', 'power', 'layers')).toBe('activity');
  });

  it("binds a layer's key without touching the activity of the same id", () => {
    const bound = withBinding(layered, '12', 'up', { action: 'activity_stop' }, 'layers');
    expect(bound.layers).toEqual({ ...layered.layers, '12': { up: { action: 'activity_stop' } } });
    expect(bound.activities).toBe(layered.activities);
    expect(withBinding(bound, '12', 'up', null, 'layers').layers?.['12']).toEqual({});
  });

  it('names the command a toggle sends without an action, its fixed value kept', () => {
    const prev = { deviceId: '2004', command: 'Play', commandId: 'c_00000002', value: 3 };
    expect(sentCommand(receiver, 1, prev)).toEqual({
      deviceId: '2004',
      command: 'Play',
      commandId: 'c_00000002',
      transport: 'ir',
      value: 3,
    });
  });

  it('shares the layer of an RF slot, or keeps its own', () => {
    expect(withLayerSlot(layered, 2).layerSlot).toBe(2);
    expect(withLayerSlot({ ...layered, layerSlot: 2 }, null)).toEqual(layered);
  });

  it('clears the layers with the activities', () => {
    expect(withoutBindings({ ...layered, layerSlot: 2 })).toEqual({
      remote: map.remote,
      activities: {},
      layers: {},
      layerSlot: 2,
      version: 2,
    });
  });

  it('auto-maps a device in a layer', () => {
    const { map: mapped, count } = autoMap(
      layered,
      'kodi',
      { ...tv, commands: ['PowerOff'] },
      'layers',
    );
    expect(count).toBe(1);
    expect(mapped.layers?.['kodi']).toEqual({
      power: { action: 'device_cmd', deviceId: '2001', command: 'PowerOff' },
    });
    expect(mapped.activities).toBe(layered.activities);
  });
});

describe('autoMap', () => {
  it('binds the keys the device has commands for, in that context only', () => {
    const device: Device = {
      id: '3001',
      name: 'Box',
      type: 'BT',
      commands: [
        'PowerToggle',
        'PowerOff',
        'Direction Up',
        'OK',
        'Volume-Up',
        'Number5',
        { name: 'KEY_BACK' },
        'Exit',
      ],
    };
    const { map: mapped, count } = autoMap(map, '10', device);
    expect(count).toBe(6);
    expect(mapped.activities?.['10']).toEqual({
      vol_up: { action: 'device_cmd', deviceId: '3001', command: 'Volume-Up' },
      power: { action: 'device_cmd', deviceId: '3001', command: 'PowerToggle' },
      '5': { action: 'device_cmd', deviceId: '3001', command: 'Number5' },
      up: { action: 'device_cmd', deviceId: '3001', command: 'Direction Up' },
      select: { action: 'device_cmd', deviceId: '3001', command: 'OK' },
      back: { action: 'device_cmd', deviceId: '3001', command: 'Exit' },
    });
    expect(mapped.activities?.['-1']).toBe(map.activities?.['-1']);
  });

  it('keeps the fixed value of a key already bound to the command it maps', () => {
    const device: Device = { id: '3001', name: 'Box', type: 'BT', commands: ['OK', 'Exit'] };
    const start = withBinding(
      withBinding(map, '10', 'select', {
        action: 'device_cmd',
        deviceId: '3001',
        command: 'OK',
        value: 7,
      }),
      '10',
      'back',
      { action: 'device_cmd', deviceId: '3001', command: 'Home', value: 9 },
    );
    const keys = autoMap(start, '10', device).map.activities?.['10'];
    expect(keys?.select).toEqual({
      action: 'device_cmd',
      deviceId: '3001',
      command: 'OK',
      value: 7,
    });
    expect(keys?.back).toEqual({ action: 'device_cmd', deviceId: '3001', command: 'Exit' });
  });

  it('binds only the keys whose command it finds', () => {
    expect(autoMap(map, '-1', { ...player, commands: ['KEY_ENTER'] })).toEqual({
      map: withBinding(map, '-1', 'select', {
        action: 'device_cmd',
        deviceId: '2002',
        command: 'KEY_ENTER',
      }),
      count: 1,
    });
    expect(autoMap(map, '-1', { ...tv, commands: [] }).count).toBe(0);
  });
});

describe('a binding saved under a generic Consumer name', () => {
  const stop = { action: 'activity_stop' };
  const start = { action: 'activity_start', activityId: '1001' };

  it('is the named key’s, unless the key has one under its own name', () => {
    const old: BtRemoteMap = { activities: { '-1': { consumer_0x00e9: stop } } };
    expect(bindingOf(old, '-1', 'vol_up')).toEqual(stop);
    expect(keyState(old, '10', 'vol_up')).toBe('inherited');
    const both = { activities: { '-1': { consumer_0x00e9: stop, vol_up: start } } };
    expect(bindingOf(both, '-1', 'vol_up')).toEqual(start);
  });

  it('takes the first of a key’s usages in the Hub’s order', () => {
    const blue = { activities: { '-1': { consumer_0x006d: stop, consumer_0x006b: start } } };
    expect(bindingOf(blue, '-1', 'blue')).toEqual(start);
  });

  it('is replaced when the key is bound or cleared, in that context only', () => {
    const old: BtRemoteMap = {
      activities: { '-1': { consumer_0x00e9: stop }, '10': { consumer_0x00e9: stop } },
    };
    expect(withBinding(old, '-1', 'vol_up', start).activities).toEqual({
      '-1': { vol_up: start },
      '10': { consumer_0x00e9: stop },
    });
    expect(withBinding(old, '-1', 'vol_up', null).activities?.['-1']).toEqual({});
  });

  it('keeps nothing in a layer as nothing', () => {
    const map: BtRemoteMap = { layers: { menu: { consumer_0x00e9: null } } };
    expect(bindingKind(bindingOf(map, 'menu', 'vol_up', 'layers'))).toBe('none');
  });
});
