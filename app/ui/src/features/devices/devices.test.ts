import { describe, expect, it } from 'vitest';
import type { Device, DeviceStateEntry } from '../../lib/services/types';
import { deviceStateOnFixture, deviceStateUnknownFixture } from '../../test/fixtures/deviceState';
import { inventoryFixture } from '../../test/fixtures/inventory';
import {
  commandBadge,
  commandKey,
  deviceCommands,
  deviceSubtitle,
  powerCommands,
  searchDevices,
  shownDevices,
  powerState,
  stateDetails,
  transportBadge,
} from './devices';

const devices: readonly Device[] = inventoryFixture.devices;
const byId = (id: string): Device => devices.find((device) => device.id === id)!;
const [tv, player, projector, receiver, lamp] = ['2001', '2002', '2003', '2004', '2005'].map(byId);

describe('shownDevices', () => {
  it('leaves out the devices hidden from the Devices tab', () => {
    expect(shownDevices(devices)).not.toContain(projector);
    expect(shownDevices(devices)).toHaveLength(4);
  });
});

describe('transportBadge', () => {
  it.each([
    [tv, 'IR'],
    [player, 'Bluetooth'],
    [receiver, 'Network · IR'],
    [lamp, 'Home Assistant'],
  ])('labels %# by how the Hub reaches it', (device, badge) => {
    expect(transportBadge(device)).toBe(badge);
  });

  it('names the transport of a combined device command only', () => {
    const [overTcp, overIr] = receiver.commands as { name: string; transport: string }[];
    expect(commandBadge(receiver, overTcp)).toBe('Network');
    expect(commandBadge(receiver, overIr)).toBe('IR');
    expect(commandBadge(tv, { name: 'PowerOn', transport: 'ir' })).toBeUndefined();
    expect(commandBadge(receiver, { name: 'Play', transport: 'zigbee' })).toBeUndefined();
  });
});

describe('device state', () => {
  const off: DeviceStateEntry = { ...deviceStateOnFixture, power: 'off', input: null };

  it('says nothing for a device without a state source', () => {
    expect(powerState(undefined)).toBeNull();
    expect(stateDetails(undefined, true)).toEqual([]);
  });

  it('says in amber that the state is unknown when the source cannot see the device', () => {
    const unknown = { label: 'State unknown', tone: 'attention' };
    expect(powerState(deviceStateUnknownFixture)).toEqual(unknown);
    // Not available: "unknown", whatever the power says (docs/API.md 13.4 rule 2).
    expect(powerState({ ...deviceStateOnFixture, available: false })).toEqual(unknown);
    expect(stateDetails({ ...deviceStateOnFixture, available: false }, true)).toEqual([]);
  });

  it('says off only when the source says so', () => {
    expect(powerState(off)).toEqual({ label: 'Off', tone: 'inactive' });
    expect(stateDetails(off, true)).toEqual([]);
  });

  it('says on with the input, and the reported details on the device page', () => {
    expect(powerState(deviceStateOnFixture)).toEqual({ label: 'On', tone: 'live' });
    expect(stateDetails(deviceStateOnFixture)).toEqual(['HDMI 1']);
    expect(stateDetails(deviceStateOnFixture, true)).toEqual([
      'HDMI 1',
      'Vol 35',
      'Playing',
      'Example App',
    ]);
    expect(
      stateDetails({ ...deviceStateOnFixture, muted: true, playing: null, app: null }, true),
    ).toEqual(['HDMI 1', 'Vol 35', 'Muted']);
  });

  it('leaves out a volume that is not a number and a playback state it does not know', () => {
    const odd = { ...deviceStateOnFixture, volume: Number.NaN, playing: 'buffering', app: null };

    expect(stateDetails(odd as DeviceStateEntry, true)).toEqual(['HDMI 1']);
  });

  it('starts the subtitle with the state, then the model and the command count', () => {
    expect(deviceSubtitle(tv, deviceStateOnFixture)).toBe(
      'On · HDMI 1 · Example Panel-1 · 3 commands',
    );
    expect(deviceSubtitle(player, deviceStateUnknownFixture)).toBe(
      'State unknown · Example Stream-1 · 2 commands',
    );
    expect(deviceSubtitle(lamp, undefined)).toBe('1 command');
  });
});

describe('searchDevices', () => {
  it('finds devices by name, maker or model, case and accents ignored', () => {
    expect(searchDevices(devices, 'STREAM').devices).toEqual([player]);
    expect(searchDevices([{ ...tv, name: 'Récepteur' }], 'recepteur').devices).toHaveLength(1);
  });

  it('finds every matching command with its device', () => {
    const { devices: found, commands } = searchDevices(devices, 'power');

    expect(found).toEqual([]);
    expect(commands.map(({ device, command }) => `${device.id}:${command.name}`)).toEqual([
      '2001:PowerOn',
      '2001:PowerOff',
      '2002:PowerToggle',
      '2003:PowerToggle',
    ]);
  });

  it('lists every device and no command for an empty search', () => {
    const { devices: found, commands } = searchDevices(devices, '  ');

    expect(found).toEqual(devices);
    expect(commands).toEqual([]);
  });
});

describe('commandKey', () => {
  it('tells apart two commands of one name and no id', () => {
    const twice: Device = { ...tv, commands: ['Mute', { name: 'Mute', keyCode: '0000' }] };

    const keys = deviceCommands(twice).map(commandKey);

    expect(new Set(keys).size).toBe(2);
  });
});

describe('powerCommands', () => {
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
