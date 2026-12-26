import { describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../lib/services/http';
import type { Device, RemoteSlotMap, RfStatus } from '../../lib/services/types';
import { ROLE_KEYS } from '../activities/editor/control-roles';
import { bindKeys } from './keys';
import { MAPPED_KEYS, mappedKeys, readRemotes } from './mapped-keys';

const named = (...names: string[]) => names.map((name) => ({ name }));

/** Montezumeflex's living room: the receiver's name reads as the sound device. */
const marantz: Device = {
  id: '11',
  name: 'Marantz',
  type: 'IR',
  commands: named('VolumeUp', 'VolumeDown', 'Mute', 'DirectionUp'),
};
const tv: Device = {
  id: '12',
  name: 'Living Room',
  type: 'IR',
  commands: [
    ...named('VolumeUp', 'VolumeDown', 'Mute', 'DirectionUp', 'Number1'),
    { id: 'p1', name: 'Volume+', transport: 'plugin', plugin: 'tv' },
  ],
};
const devices = [marantz, tv];
const bind = (deviceId: string, command: string) => ({ action: 'device_cmd', deviceId, command });
const mapOf = (activities: RemoteSlotMap['activities']): RemoteSlotMap => ({ activities });

describe('the keys the remotes’ maps give the keypad', () => {
  it('sends the volume to the TV the Buttons step chose, not to the receiver its name suggests', () => {
    // Today's guess: "Marantz" reads as a receiver, which takes the volume.
    expect(bindKeys(devices).volumeUp?.device.id).toBe(marantz.id);
    const map = mapOf({
      '7': {
        VolumeUp: bind(tv.id, 'VolumeUp'),
        VolumeDown: bind(tv.id, 'VolumeDown'),
        VolumeMute: bind(tv.id, 'Mute'),
      },
    });

    const { keys } = mappedKeys([map], '7', devices);

    expect(keys.volumeUp).toEqual({ device: tv, command: { name: 'VolumeUp' } });
    expect(keys.volumeDown?.device.id).toBe(tv.id);
    expect(keys.mute).toEqual({ device: tv, command: { name: 'Mute' } });
    // A key the map does not bind is left to the guess.
    expect(keys.up).toBeUndefined();
  });

  it('names each keypad key after a key of a control role', () => {
    expect(new Set(Object.values(MAPPED_KEYS)).size).toBe(Object.keys(MAPPED_KEYS).length);
    const roleKeys = Object.values(ROLE_KEYS).flat();
    for (const key of Object.values(MAPPED_KEYS)) expect(roleKeys).toContain(key);
  });

  it('takes the command the binding names by id, and the fallback entry the Hub reads', () => {
    const map = mapOf({
      '-1': { DirectionUp: bind(marantz.id, 'DirectionUp') },
      '7': { VolumeUp: { ...bind(tv.id, 'Volume+'), commandId: 'p1', transport: 'plugin' } },
    });

    const { keys } = mappedKeys([map], '7', devices);

    expect(keys.volumeUp?.command).toEqual(tv.commands[5]);
    expect(keys.up?.device.id).toBe(marantz.id);
  });

  it('takes each key from the first remote, in slot order, that sends a command with it', () => {
    const first = mapOf({
      '7': { VolumeUp: bind(tv.id, 'VolumeUp'), VolumeDown: { action: 'none' } },
    });
    const second = mapOf({
      '7': { VolumeUp: bind(marantz.id, 'VolumeUp'), VolumeDown: bind(marantz.id, 'VolumeDown') },
    });

    const { keys } = mappedKeys([first, second], '7', devices);

    expect(keys.volumeUp?.device.id).toBe(tv.id);
    expect(keys.volumeDown?.device.id).toBe(marantz.id);
  });

  it('leaves to the guess a key bound to a layer, to a gone device or to a gone command', () => {
    const map = mapOf({
      '7': {
        // A layer keeps the command it sent before (docs/API.md 7.6): the key runs the layer.
        VolumeUp: { ...bind(tv.id, 'VolumeUp'), action: 'layer_toggle', layer: 'kodi' },
        VolumeDown: bind('99', 'VolumeDown'),
        VolumeMute: bind(tv.id, 'Sleep'),
        DirectionUp: { commandId: 'x1' },
      },
    });

    expect(mappedKeys([map], '7', devices).keys).toEqual({});
    expect(mappedKeys([], '7', devices)).toEqual({ keys: {}, numberDevice: null });
  });

  it('gives the number pad the device of the number keys', () => {
    const map = mapOf({ '7': { Number1: bind(tv.id, 'Number1') } });
    expect(mappedKeys([mapOf({}), map], '7', devices).numberDevice).toBe(tv.id);
    // The activity's number pad device (docs/API.md 7.6), when no key names one.
    const numpad = mapOf({ '7': { numpadDevice: tv.id } });
    expect(mappedKeys([numpad], '7', devices).numberDevice).toBe(tv.id);
  });
});

describe('reading the paired remotes’ maps', () => {
  const slot = (number: number, extra: object = {}) => ({ slot: number, active: true, ...extra });
  const status = {
    slots: [slot(3), slot(1), slot(2, { model: 'usb_dongle' }), { slot: 4, active: false }],
  } as unknown as RfStatus;

  function httpOf(answer: (path: string) => unknown) {
    return {
      get: vi.fn(async (path: string) => {
        const reply = answer(path);
        if (reply instanceof Error) throw reply;
        return reply;
      }),
      post: vi.fn(),
    } as unknown as Pick<HubHttpClient, 'get' | 'post'> & { get: ReturnType<typeof vi.fn> };
  }

  it('reads each paired remote’s map in slot order, without the dongle or a map it cannot read', async () => {
    const http = httpOf((path) =>
      path === '/api/rf/status'
        ? status
        : path.endsWith('slot=1')
          ? new Error('offline')
          : { activities: { '7': { slot: path } } },
    );

    const maps = await readRemotes(http);

    expect(http.get.mock.calls.map(([path]) => path)).toEqual([
      '/api/rf/status',
      '/api/rf-mapping?slot=1',
      '/api/rf-mapping?slot=3',
    ]);
    expect(maps.map(({ map }) => map.activities['7']?.['slot'])).toEqual([
      '/api/rf-mapping?slot=3',
    ]);
  });

  it('reads no map when the RF status cannot be read, or is not one', async () => {
    expect(await readRemotes(httpOf(() => new Error('rf off')))).toEqual([]);
    expect(await readRemotes(httpOf(() => ({ activities: [] })))).toEqual([]);
  });
});
