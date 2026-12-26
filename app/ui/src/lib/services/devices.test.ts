import { describe, expect, it, vi } from 'vitest';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { HubError, type HubHttpClient } from './http';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  commandIndex,
  commandOf,
  createDevice,
  deleteDevice,
  deviceTransports,
  deviceUsersOf,
  firstOfEachId,
  getInventory,
  mqttButtonTopic,
  storedName,
  deviceNameTooLong,
  powerCommands,
  reorderDevices,
  saveDevice,
  sendDeviceCommand,
  sendIrCode,
} from './devices';
import type { Device } from './types';

const device = (fields: Partial<Device>): Device => ({
  id: '1',
  name: 'Device',
  type: 'Television',
  commands: [],
  ...fields,
});

describe('getInventory', () => {
  it('reads the devices from the Hub', async () => {
    const http = { get: vi.fn(async () => inventoryFixture) };
    const client = http as unknown as HubHttpClient;

    await expect(getInventory(client)).resolves.toEqual(inventoryFixture);
    expect(http.get).toHaveBeenCalledWith('/api/inventory');
  });
});

describe('sendDeviceCommand', () => {
  it('sends the command to that device as a person press', async () => {
    const http = { post: vi.fn(async () => ({ ok: true })) };
    const client = http as unknown as HubHttpClient;

    await sendDeviceCommand(client, '2001', { name: 'PowerOn', keyCode: '0000', port: 7 });

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2001',
      command: 'PowerOn',
      live: true,
    });
  });

  it('names the id, transport and plugin of a combined device command', async () => {
    const http = { post: vi.fn(async () => ({ ok: true })) };
    const client = http as unknown as HubHttpClient;

    await sendDeviceCommand(client, '12', {
      id: 'c_0000000a',
      name: 'Play',
      transport: 'plugin',
      plugin: 'kodi',
    });

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '12',
      command: 'Play',
      commandId: 'c_0000000a',
      transport: 'plugin',
      plugin: 'kodi',
      live: true,
    });
  });

  it('sends a fixed value with the command when one is given', async () => {
    const http = { post: vi.fn(async () => ({ ok: true })) };
    const client = http as unknown as HubHttpClient;

    await sendDeviceCommand(client, '23', { name: 'Input', transport: 'ha' }, { value: 'HDMI 2' });

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '23',
      command: 'Input',
      transport: 'ha',
      value: 'HDMI 2',
      live: true,
    });
  });

  it('names the part of a held key, and leaves a tap as the route default', async () => {
    const http = {
      post: vi.fn(async (path: string, body: unknown, options?: unknown) => ({
        ok: true,
        path,
        body,
        options,
      })),
    };
    const client = http as unknown as HubHttpClient;

    for (const action of ['press', 'hold', 'release', 'tap'] as const) {
      await sendDeviceCommand(client, '2001', { name: 'VolumeUp' }, { action });
    }

    const key = { deviceId: '2001', command: 'VolumeUp', live: true };
    expect(http.post.mock.calls.map(([, ...rest]) => rest)).toEqual([
      [{ ...key, action: 'press' }],
      [{ ...key, action: 'hold' }],
      // The release outlives a page closed while the key is held.
      [{ ...key, action: 'release' }, { keepalive: true }],
      [key],
    ]);
  });

  it('keeps to the name for the command of a single-transport device', async () => {
    const http = { post: vi.fn(async () => ({ ok: true })) };
    const client = http as unknown as HubHttpClient;

    await sendDeviceCommand(client, '1', { id: '7', name: 'Mute', keyCode: '0000' });

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '1',
      command: 'Mute',
      live: true,
    });
  });

  it('sends a program command without live, naming it by its id, with time for its gap', async () => {
    const http = { post: vi.fn(async () => ({ ok: true })) };
    const client = http as unknown as HubHttpClient;

    await sendDeviceCommand(client, '1', { id: 7, name: 'Mute', keyCode: '0000' }, { live: false });

    expect(http.post).toHaveBeenCalledWith(
      '/api/ir-send',
      { deviceId: '1', command: 'Mute', commandId: '7' },
      { timeoutMs: 30000 },
    );
  });
});

describe('firstOfEachId', () => {
  it('keeps the first device of an id, the one the Hub sends to', () => {
    const first = device({ id: '1', name: 'First' });
    const other = device({ id: '2' });

    expect(firstOfEachId([first, other, device({ id: '1', name: 'Imported' })])).toEqual([
      first,
      other,
    ]);
  });
});

describe('sendDeviceCommand without a transport', () => {
  it('sends no empty transport or plugin', async () => {
    const http = { post: vi.fn(async () => ({ ok: true })) };
    const client = http as unknown as HubHttpClient;

    await sendDeviceCommand(client, '12', { id: 'c_1', name: 'Play', transport: '', plugin: '' });
    await sendDeviceCommand(client, '12', { name: 'Play', transport: 'ir', plugin: '' });

    expect(http.post).toHaveBeenNthCalledWith(1, '/api/ir-send', {
      deviceId: '12',
      command: 'Play',
      live: true,
    });
    expect(http.post).toHaveBeenNthCalledWith(2, '/api/ir-send', {
      deviceId: '12',
      command: 'Play',
      transport: 'ir',
      live: true,
    });
  });
});

describe('commandOf', () => {
  it('reads a bare command name as a command', () => {
    expect(commandOf('Mute')).toEqual({ name: 'Mute' });
    expect(commandOf({ name: 'Mute', keyCode: 'x' })).toEqual({ name: 'Mute', keyCode: 'x' });
  });
});

describe('commandIndex', () => {
  const commands = [
    { id: 'a', name: 'Play' },
    { id: 'b', name: 'play', transport: 'ir' },
    { id: 'c', name: 'play', transport: 'http' },
  ];

  it('finds a command by its id, then its exact name, then its name in another case', () => {
    expect(commandIndex(commands, { command: 'Play', commandId: 'c' })).toBe(2);
    expect(commandIndex(commands, { command: 'play' })).toBe(1);
    expect(commandIndex(commands, { command: 'play', transport: 'http' })).toBe(2);
    expect(commandIndex(commands, { command: 'PLAY' })).toBe(0);
    expect(commandIndex(commands, { command: 'PLAY', transport: 'http' })).toBe(2);
    expect(commandIndex(commands, { command: 'Stop' })).toBe(-1);
    expect(commandIndex(commands, {})).toBe(-1);
  });

  it('tells one name of two plugins apart', () => {
    const plugins = ['kodi', 'cec'].map((plugin) => ({
      name: 'Play',
      transport: 'plugin',
      plugin,
    }));
    const play = { command: 'Play', transport: 'plugin' };
    expect(commandIndex(plugins, { ...play, plugin: 'cec' })).toBe(1);
    expect(commandIndex(plugins, { ...play, command: 'play', plugin: 'cec' })).toBe(1);
    // A plugin that is gone leaves the name.
    expect(commandIndex(plugins, { ...play, plugin: 'other' })).toBe(0);
  });
});

describe('deviceTransports', () => {
  it.each<[string, Partial<Device>, string[]]>([
    ['an infrared TV', { type: 'Television', controlPort: 7 }, ['ir']],
    ['an infrared TV linked to a Bluetooth host', { type: 'Television', bdaddr: 'AA' }, ['ir']],
    ['a Bluetooth device', { type: 'BT' }, ['bluetooth']],
    ['a Bluetooth HID device', { type: 'BTHID' }, ['bluetooth']],
    ['a Bluetooth keyboard', { type: 'Bluetooth Keyboard' }, ['bluetooth']],
    ['an MQTT device', { type: 'MQTT' }, ['mqtt']],
    ['a device switched to MQTT', { type: 'Light', mqttEnabled: true }, ['mqtt']],
    ['an HTTP device', { type: 'HTTP' }, ['network']],
    ['a TCP device', { type: 'TCP' }, ['network']],
    ['a plugin device', { type: 'plugin:kodi', plugin: 'kodi' }, ['plugin']],
    ['a plugin device by type only', { type: 'plugin:kodi' }, ['plugin']],
    ['a Home Assistant device', { type: 'HomeAssistant' }, ['ha']],
    [
      'a combined device, primary first, each badge once',
      { type: 'Combined', transports: ['tcp', 'http', 'ir', 'bt'] },
      ['network', 'ir', 'bluetooth'],
    ],
    ['a combined device without a list', { type: 'Combined' }, ['ir']],
  ])('gives %s its badge', (_name, fields, expected) => {
    expect(deviceTransports(device(fields))).toEqual(expected);
  });
});

describe('powerCommands', () => {
  const byId = (id: string): Device => inventoryFixture.devices.find((d) => d.id === id)!;
  const [tv, player, projector, lamp] = ['2001', '2002', '2003', '2005'].map(byId);

  it('finds discrete power commands', () => {
    expect(powerCommands(tv)).toEqual({
      on: tv.commands[0],
      off: tv.commands[1],
    });
  });

  it('finds a toggle, also stored as a bare name', () => {
    expect(powerCommands(player)).toEqual({ toggle: player.commands[1] });
    expect(powerCommands(projector)).toEqual({ toggle: { name: 'PowerToggle' } });
  });

  it('reads the names the Hub treats as power, case ignored, and no others', () => {
    const device = { ...lamp, commands: ['Power On', 'poweron', 'POWEROFF', 'Power'] };
    expect(powerCommands(device)).toEqual({
      on: { name: 'poweron' },
      off: { name: 'POWEROFF' },
      toggle: { name: 'Power' },
    });
  });

  it('has none for a device without power commands', () => {
    expect(powerCommands(lamp)).toEqual({});
  });
});

describe('sendIrCode', () => {
  it('sends a code as it is, on a port and with the press repeats given', async () => {
    const http = { post: vi.fn(async () => ({ success: true })) };
    const client = http as unknown as HubHttpClient;

    await sendIrCode(client, '0000 006d 0001 0000 0010 0020', { port: 2, repeats: 0 });
    await sendIrCode(client, 'G:NEC1:(1)()():3', { port: 7 });

    expect(http.post.mock.calls).toEqual([
      ['/api/ir-send', { pronto: '0000 006d 0001 0000 0010 0020', port: 2, repeats: 0 }],
      ['/api/ir-send', { pronto: 'G:NEC1:(1)()():3', port: 7 }],
    ]);
  });
});

describe('saveDevice', () => {
  it('sends the device id with only the settings given', async () => {
    const http = mockHubHttp(vi.fn(), async () => ({ ok: true, deviceId: '7' }));

    await saveDevice(http, '7', { interKeyDelay: 150, stateSource: null });

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '7',
      interKeyDelay: 150,
      stateSource: null,
    });
  });

  it('fails on an answer that says it did not save', async () => {
    const http = mockHubHttp(vi.fn(), async () => ({ ok: false }));

    await expect(saveDevice(http, '7', { name: 'TV' })).rejects.toBeInstanceOf(HubError);
  });
});

describe('deleteDevice', () => {
  it('deletes the device by its id', async () => {
    const http = mockHubHttp(vi.fn(), async () => ({ ok: true }));

    await deleteDevice(http, '7');

    expect(http.post).toHaveBeenCalledWith('/api/device-delete', { deviceId: '7' });
  });

  it('fails for a device the Hub does not have, which it answers with ok false', async () => {
    const http = mockHubHttp(vi.fn(), async () => ({ ok: false }));

    await expect(deleteDevice(http, '7')).rejects.toBeInstanceOf(HubError);
  });
});

describe('reorderDevices', () => {
  it('posts the complete order of every device id', async () => {
    const http = mockHubHttp(vi.fn(), async () => ({ ok: true }));

    await reorderDevices(http, ['2002', '2001', '2003', '2004', '2005']);

    expect(http.post).toHaveBeenCalledWith('/api/devices-reorder', {
      order: ['2002', '2001', '2003', '2004', '2005'],
    });
  });

  it('fails on an answer that says it did not store the order', async () => {
    const http = mockHubHttp(vi.fn(), async () => ({ ok: false }));

    await expect(reorderDevices(http, ['2002', '2001'])).rejects.toBeInstanceOf(HubError);
  });
});

describe('deviceUsersOf', () => {
  const users = [{ type: 'activity', id: '10', name: 'Watch TV', fields: ['deviceIds'] }];

  it('reads what uses a device from a refused delete', () => {
    const error = new HubError('http', 'Device is in use', { status: 409, data: { users } });

    expect(deviceUsersOf(error)).toEqual(users);
  });

  it('has none for any other failure', () => {
    expect(deviceUsersOf(new HubError('http', 'Busy', { status: 409, data: {} }))).toBeNull();
    expect(deviceUsersOf(new HubError('http', 'x', { status: 500, data: { users } }))).toBeNull();
    expect(deviceUsersOf(new Error('offline'))).toBeNull();
  });
});

describe('createDevice', () => {
  it('saves the device without an id and resolves with the one the Hub gave it', async () => {
    const http = { post: vi.fn(async () => ({ ok: true, deviceId: '7', id: '7' })) };
    const device = { name: 'TV', type: 'IR', manufacturer: 'LG', model: 'C2', icon: 'tv' };

    await expect(createDevice(http as unknown as HubHttpClient, device)).resolves.toBe('7');
    expect(http.post).toHaveBeenCalledWith('/api/device-save', device);
  });
});

describe('mqttButtonTopic', () => {
  it.each([
    ['Den / AVR', 'den_avr'],
    ['テレビ', 'テレビ'],
    ['Café TV', 'café_tv'],
    ['!!!', 'device'],
  ])('makes one topic level of %s', (name, level) => {
    expect(mqttButtonTopic(name)).toBe(`{base_topic}/button/${level}/{command}`);
  });
});

describe('storedName', () => {
  it.each([
    ['TV <Living>', 'TV Living'],
    ['Den\tAVR\u007f', 'DenAVR'],
    ['<>', 'Device'],
  ])('keeps of %j what the Hub stores', (name, stored) => {
    expect(storedName(name)).toBe(stored);
  });
});

describe('deviceNameTooLong', () => {
  it('counts the bytes the Hub keeps, not the characters', () => {
    expect(deviceNameTooLong('a'.repeat(255))).toBe(false);
    expect(deviceNameTooLong('é'.repeat(127))).toBe(false);
    expect(deviceNameTooLong('a'.repeat(254) + 'é')).toBe(true);
  });
});
