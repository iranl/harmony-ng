import { describe, expect, it } from 'vitest';
import type { Device, DeviceStateEntry } from '../../lib/services/types';
import { deviceStateOnFixture, deviceStateUnknownFixture } from '../../test/fixtures/deviceState';
import { inventoryFixture } from '../../test/fixtures/inventory';
import {
  commandBadge,
  commandKey,
  commandsEditable,
  commandTransport,
  deviceCommands,
  deviceSubtitle,
  isLockedCommand,
  nameTaken,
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

describe('command rules', () => {
  const PRONTO = '0000 006D 0000 0002 0010 0020';
  const irTv: Device = { id: '1', name: 'TV', type: 'IR', commands: [] };
  const stick: Device = { id: '2', name: 'Stick', type: 'BT', commands: [] };
  const combined: Device = {
    id: '3',
    name: 'Receiver',
    type: 'Combined',
    transports: ['tcp', 'bt'],
    commands: [],
  };

  describe('commandTransport', () => {
    it('takes a combined command’s own transport, else the device’s first', () => {
      expect(commandTransport(combined, { name: 'Home', transport: 'bt' })).toBe('bluetooth');
      expect(commandTransport(combined, { name: 'Play' })).toBe('network');
      expect(commandTransport(combined, { name: 'Odd', transport: 'zigbee' })).toBe('network');
    });

    it('takes the device’s transport otherwise, whatever the command says', () => {
      expect(commandTransport(stick, { name: 'Home', transport: 'ir' })).toBe('bluetooth');
      expect(commandTransport(stick, { name: 'Mute', raw: PRONTO })).toBe('bluetooth');
    });

    it('takes Bluetooth for an infrared device’s keyboard, PS3 and broadcast commands', () => {
      expect(commandTransport(irTv, { name: 'OK', keyCode: 'HID:07:0052' })).toBe('bluetooth');
      expect(commandTransport(irTv, { name: 'Beacon', raw: 'BLEADV:0201' })).toBe('bluetooth');
      expect(commandTransport(irTv, { name: 'Mute', raw: PRONTO })).toBe('ir');
      expect(commandTransport(combined, { name: 'OK', raw: 'HID:07:0052' })).toBe('network');
    });
  });

  describe('isLockedCommand', () => {
    it('locks Connect and Disconnect of a Bluetooth link only', () => {
      expect(isLockedCommand(stick, { name: 'Connect' })).toBe(true);
      expect(isLockedCommand(combined, { name: 'Disconnect', transport: 'bt' })).toBe(true);
      expect(isLockedCommand(combined, { name: 'Connect', transport: 'tcp' })).toBe(false);
      expect(isLockedCommand(irTv, { name: 'Connect' })).toBe(false);
    });

    it('ignores case, as the Hub does', () => {
      expect(isLockedCommand(stick, { name: 'connect' })).toBe(true);
    });
  });

  describe('nameTaken', () => {
    const mute = { id: 'c_1', name: 'Mute' };
    const power = { id: 'c_2', name: 'Power' };

    it('finds another command of a device with the name', () => {
      const tv = { ...irTv, commands: [mute, power] };
      expect(nameTaken(tv, mute, ' Power ')).toBe(true);
      expect(nameTaken(tv, mute, 'power')).toBe(false);
      expect(nameTaken(tv, mute, 'Mute')).toBe(false);
    });

    it('takes the slot and ignores case on a combined device', () => {
      const home = { id: 'c_3', name: 'Home', transport: 'bt' };
      const play = { id: 'c_4', name: 'Play', transport: 'tcp' };
      const receiver = { ...combined, commands: [home, play] };
      expect(nameTaken(receiver, play, 'HOME')).toBe(false);
      expect(nameTaken(receiver, { id: 'c_5', name: 'Back', transport: 'bt' }, 'home')).toBe(true);
    });
  });

  describe('commandsEditable', () => {
    it('leaves a Home Assistant device’s commands to its catalog', () => {
      expect(commandsEditable({ ...irTv, type: 'HomeAssistant' })).toBe(false);
      expect(commandsEditable(receiver)).toBe(true);
    });
  });
});
