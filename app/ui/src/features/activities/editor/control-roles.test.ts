import { describe, expect, it } from 'vitest';
import type { Device, RemoteSlotMap } from '../../../lib/services/types';
import { lamp, receiver, streamer, tv } from '../../../test/fixtures/remote';
import {
  keepRoles,
  proposeRoles,
  ROLE_KEYS,
  roleCount,
  roleDevices,
  roleKeys,
  withRoles,
} from './control-roles';

/** A combined device (docs/API.md 3.10): VolumeUp over infrared and over a plugin. */
const combined: Device = {
  id: '3009',
  name: 'Samsung TV',
  type: 'IR',
  commands: [
    { id: 'a1', name: 'VolumeUp', transport: 'ir' },
    { id: 'b2', name: 'VolumeUp', transport: 'plugin', plugin: 'samsung-tv' },
    { id: 'c3', name: 'VolumeDown', transport: 'ir' },
  ],
};
const devices = [receiver, streamer, tv, lamp, combined];
const volume = (id: string) => ({ ...keepRoles(), volume: id });
const bind = (deviceId: string, command: string) => ({
  type: 'command',
  action: 'device_cmd',
  deviceId,
  command,
});

describe('control roles', () => {
  it('finds each key’s command by the presets’ names', () => {
    expect(roleKeys('volume', receiver)).toEqual([
      { key: 'VolumeUp', command: 'VolumeUp' },
      { key: 'VolumeDown', command: 'VolumeDown' },
      { key: 'VolumeMute', command: 'Mute' },
    ]);
    // The streamer's "1" and "2" are number keys, its PlayPause both Play and Pause.
    expect(roleKeys('numbers', streamer).map(({ key }) => key)).toEqual(['Number1', 'Number2']);
    expect(roleKeys('playback', streamer)).toEqual([
      { key: 'Rewind', command: 'Rewind' },
      { key: 'Play', command: 'PlayPause' },
      { key: 'FastForward', command: 'FastForward' },
      { key: 'Pause', command: 'PlayPause' },
    ]);
    expect(roleKeys('channels', null)).toEqual([]);
  });

  it('proposes the device with most of each role’s commands, a source before the TV', () => {
    expect(proposeRoles(devices)).toEqual({
      volume: receiver.id,
      navigation: streamer.id,
      playback: streamer.id,
      channels: tv.id,
      numbers: tv.id,
    });
    // The TV and the receiver both have Mute only: the receiver, as a source, takes it.
    const muteOnly = (device: Device): Device => ({ ...device, commands: [{ name: 'Mute' }] });
    const television = { ...muteOnly(tv), type: 'Television' };
    expect(proposeRoles([television, muteOnly(receiver)]).volume).toBe(receiver.id);
    // Two sources alike: the one powered on first.
    expect(proposeRoles([muteOnly(lamp), muteOnly(receiver)]).volume).toBe(lamp.id);
    expect(proposeRoles([lamp])).toEqual(keepRoles());
  });

  it('does not let the colour keys decide who gets the channel keys', () => {
    const having = (device: Device, ...names: string[]): Device => ({
      ...device,
      commands: names.map((name) => ({ name })),
    });
    const channels = ['ChannelUp', 'ChannelDown'];
    const colours = ['Red', 'Green', 'Yellow', 'Blue'];
    const television = { ...having(tv, ...channels, ...colours), type: 'Television' };

    // A cable box without colour keys keeps the channels, whatever the order.
    const box = having(receiver, ...channels);
    expect(proposeRoles([television, box]).channels).toBe(box.id);
    expect(proposeRoles([box, television]).channels).toBe(box.id);
    // A source with only colour keys does not take them from the TV.
    expect(proposeRoles([having(receiver, ...colours), television]).channels).toBe(tv.id);
    // Two sources with the channel keys: the one with colour keys too.
    const coloured = having(streamer, ...channels, ...colours);
    expect(proposeRoles([box, coloured]).channels).toBe(coloured.id);
  });

  it('counts the keys set of every role’s keys', () => {
    const total = Object.values(ROLE_KEYS).flat().length;

    expect(roleCount(proposeRoles(devices), devices)).toEqual({ set: 3 + 7 + 4 + 6 + 10, total });
    expect(roleCount(keepRoles(), devices)).toEqual({ set: 0, total });
    // A device the list no longer has sets nothing.
    expect(roleCount({ ...keepRoles(), volume: 'gone' }, devices).set).toBe(0);
  });

  it('binds the chosen roles’ keys in the activity only, and leaves the map it was given', () => {
    const map: RemoteSlotMap = {
      activities: {
        '1101': { VolumeUp: { ...bind(tv.id, 'Mute'), longPress: bind(tv.id, 'Mute') } },
        '1102': { VolumeUp: bind(tv.id, 'Mute') },
      },
      devices: {},
    };
    const before = structuredClone(map);
    const next = withRoles(map, '1101', { ...keepRoles(), volume: receiver.id }, devices);

    expect(next.activities['1101']).toEqual({
      VolumeUp: { ...bind(receiver.id, 'VolumeUp'), longPress: bind(tv.id, 'Mute') },
      VolumeDown: bind(receiver.id, 'VolumeDown'),
      VolumeMute: bind(receiver.id, 'Mute'),
    });
    expect(next.activities['1102']).toEqual(before.activities['1102']);
    expect(map).toEqual(before);
  });

  it('leaves a key the device has no command for, and a map it binds nothing in', () => {
    const empty: RemoteSlotMap = { activities: {} };
    expect(withRoles(empty, '9', { ...keepRoles(), channels: lamp.id }, devices)).toBe(empty);
    // The activity becomes the map's only one: an empty "-1" keeps it from being every
    // activity's fallback.
    expect(withRoles(empty, '9', volume(receiver.id), devices).activities).toEqual({
      '-1': {},
      '9': {
        VolumeUp: bind(receiver.id, 'VolumeUp'),
        VolumeDown: bind(receiver.id, 'VolumeDown'),
        VolumeMute: bind(receiver.id, 'Mute'),
      },
    });

    const kept = withRoles(
      { activities: { '9': { Guide: bind(tv.id, 'Guide') } } },
      '9',
      { ...keepRoles(), navigation: receiver.id },
      devices,
    );
    expect(kept.activities['9']!['Guide']).toEqual(bind(tv.id, 'Guide'));
    expect(kept.activities['9']!['Select']).toEqual(bind(receiver.id, 'Enter'));
  });

  it('reads the devices a role’s keys go to now, also under the older field name', () => {
    const map: RemoteSlotMap = {
      activities: {
        '1101': {
          VolumeUp: bind(receiver.id, 'VolumeUp'),
          VolumeDown: { targetDevice: tv.id, command: 'VolumeDown' },
          VolumeMute: bind(receiver.id, 'Mute'),
          Select: {},
        },
      },
    };

    expect(roleDevices(map, '1101', 'volume', devices)).toEqual([receiver.id, tv.id]);
    expect(roleDevices(map, '1101', 'navigation', devices)).toEqual([]);
  });

  it('finds the role’s keys as the Hub does: the fallback entry, the number pad device', () => {
    const map: RemoteSlotMap = {
      activities: {
        '-1': { VolumeUp: bind(receiver.id, 'VolumeUp'), Guide: { action: 'layer_toggle' } },
        '1101': { numpadDevice: tv.id },
      },
    };

    expect(roleDevices(map, '1101', 'volume', devices)).toEqual([receiver.id]);
    // Number keys go to the number pad device's commands of their name.
    expect(roleDevices(map, '1101', 'numbers', devices)).toEqual([tv.id]);
    // A key bound to something else than a device command sends to no device.
    expect(roleDevices(map, '1101', 'navigation', devices)).toEqual([]);
  });

  it('leaves a key that already sends that command, whatever its transport, and writes nothing', () => {
    const onPlugin = {
      type: 'command',
      action: 'device_cmd',
      deviceId: combined.id,
      command: 'VolumeUp',
      commandId: 'b2',
      transport: 'plugin',
      plugin: 'samsung-tv',
      value: 0.5,
    };
    const map: RemoteSlotMap = {
      activities: {
        '-1': { VolumeDown: { deviceId: combined.id, command: 'VolumeDown' } },
        '7': { VolumeUp: onPlugin },
      },
    };

    // VolumeDown comes from the fallback entry, without "type", and already does what is asked.
    expect(withRoles(map, '7', volume(combined.id), devices)).toBe(map);
  });

  it('writes the command’s reference, and keeps confirm, multi-press and a fixed value', () => {
    const map: RemoteSlotMap = {
      activities: {
        '-1': {},
        '7': {
          VolumeUp: {
            ...bind(receiver.id, 'VolumeUp'),
            confirm: true,
            doublePress: bind(tv.id, 'Mute'),
            longPressMs: 900,
          },
          VolumeDown: { ...bind(combined.id, 'VolumeUp'), commandId: 'b2', value: 3 },
        },
      },
    };
    const next = withRoles(map, '7', volume(combined.id), devices).activities['7']!;

    expect(next['VolumeUp']).toEqual({
      ...bind(combined.id, 'VolumeUp'),
      commandId: 'a1',
      transport: 'ir',
      confirm: true,
      doublePress: bind(tv.id, 'Mute'),
      longPressMs: 900,
    });
    expect(next['VolumeDown']).toEqual({
      ...bind(combined.id, 'VolumeDown'),
      commandId: 'c3',
      transport: 'ir',
    });
    // The same command again is left as it is, its value with it.
    const again = withRoles(
      { activities: { '-1': {}, '7': { VolumeMute: { ...bind(receiver.id, 'Mute'), value: 4 } } } },
      '7',
      volume(receiver.id),
      devices,
    );
    expect(again.activities['7']!['VolumeMute']).toEqual({
      ...bind(receiver.id, 'Mute'),
      value: 4,
    });
  });

  it('leaves a key bound by hand to something else than a device command', () => {
    const layer = { action: 'layer_toggle', layer: 'tv' };
    const map: RemoteSlotMap = {
      activities: {
        '-1': {},
        '7': { VolumeUp: layer, VolumeDown: {}, VolumeMute: { type: 'none' } },
      },
    };

    expect(withRoles(map, '7', volume(receiver.id), devices)).toBe(map);
    // A key with only a long press gets its press.
    const held = { longPress: bind(tv.id, 'Mute') };
    const next = withRoles(
      { activities: { '-1': {}, '7': { VolumeUp: held } } },
      '7',
      volume(receiver.id),
      devices,
    );
    expect(next.activities['7']!['VolumeUp']).toEqual({
      ...bind(receiver.id, 'VolumeUp'),
      ...held,
    });
  });

  it('resolves what a key sends now with every device, a number pad device outside the activity', () => {
    const map: RemoteSlotMap = {
      activities: { '-1': { Number1: bind(tv.id, 'Number1') }, '7': { numpadDevice: streamer.id } },
    };
    const numbers = { ...keepRoles(), numbers: tv.id };

    // The streamer takes the number keys in activity 7: the TV's are written there.
    const next = withRoles(map, '7', numbers, [tv], devices);
    expect(next.activities['7']!['Number1']).toEqual(bind(tv.id, 'Number1'));
  });

  it('keeps an action the activity gets from the fallback entry, and binds over nothing there', () => {
    const map: RemoteSlotMap = {
      activities: {
        '-1': { Guide: { action: 'layer_toggle', layer: 'tv' }, Info: { type: 'none' } },
        '7': { Select: {} },
      },
    };
    const next = withRoles(map, '7', { ...keepRoles(), navigation: tv.id }, devices);

    expect(next.activities['7']).not.toHaveProperty('Guide');
    expect(next.activities['7']!['Info']).toEqual(bind(tv.id, 'Info'));
  });

  it('takes along the multi-press and confirm a key gets from the "-1" or "default" entry', () => {
    const start = { action: 'activity_start', activityId: '9' };
    for (const fallback of ['-1', 'default']) {
      const map: RemoteSlotMap = {
        activities: {
          [fallback]: {
            Guide: { ...bind(receiver.id, 'Guide'), longPress: start, longPressMs: 800 },
            Info: { longPress: { action: 'activity_stop' } },
            Exit: { ...bind(receiver.id, 'Exit'), confirm: true },
          },
          '7': {},
        },
      };
      const next = withRoles(map, '7', { ...keepRoles(), navigation: tv.id }, devices);
      const own = next.activities['7']!;

      expect(own['Guide']).toEqual({ ...bind(tv.id, 'Guide'), longPress: start, longPressMs: 800 });
      expect(own['Info']).toEqual({
        ...bind(tv.id, 'Info'),
        longPress: { action: 'activity_stop' },
      });
      expect(own['Exit']).toEqual({ ...bind(tv.id, 'Exit'), confirm: true });
      // Copied: the fallback entry's own stays apart.
      expect((own['Guide'] as { longPress: unknown }).longPress).not.toBe(start);
    }
  });

  it('leaves out the multi-press of the map’s only other activity, which the Hub falls back to', () => {
    const map: RemoteSlotMap = {
      activities: {
        '5': { Exit: { ...bind(receiver.id, 'Exit'), longPress: { action: 'activity_stop' } } },
      },
    };
    const next = withRoles(map, '7', { ...keepRoles(), navigation: tv.id }, devices);

    expect(next.activities['7']!['Exit']).toEqual(bind(tv.id, 'Exit'));
  });

  it('takes a key stored with "type" only, or with targetDevice, as the command it sends', () => {
    const map: RemoteSlotMap = {
      activities: {
        '-1': {},
        '7': {
          VolumeUp: { type: 'command', deviceId: receiver.id, command: 'VolumeUp' },
          VolumeDown: { targetDevice: receiver.id, command: 'VolumeDown' },
          VolumeMute: bind(receiver.id, 'Mute'),
        },
      },
    };

    expect(withRoles(map, '7', volume(receiver.id), devices)).toBe(map);
  });

  it('gives a key with only a double press its press', () => {
    const held = { doublePress: bind(tv.id, 'Mute') };
    const next = withRoles(
      { activities: { '-1': {}, '7': { VolumeUp: held } } },
      '7',
      volume(receiver.id),
      devices,
    );

    expect(next.activities['7']!['VolumeUp']).toEqual({
      ...bind(receiver.id, 'VolumeUp'),
      ...held,
    });
  });
});
