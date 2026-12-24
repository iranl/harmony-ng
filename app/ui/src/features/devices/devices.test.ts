import { describe, expect, it } from 'vitest';
import { haCombinedFixture, haLightsFixture } from '../../test/fixtures/haDevices';
import type { Device, DeviceCommand, DeviceStateEntry } from '../../lib/services/types';
import { deviceStateOnFixture, deviceStateUnknownFixture } from '../../test/fixtures/deviceState';
import { inventoryFixture } from '../../test/fixtures/inventory';
import {
  canConfirm,
  commandBadge,
  commandDetails,
  commandKey,
  commandNetTransport,
  commandPlugin,
  commandsEditable,
  commandTransport,
  deviceCommands,
  deviceSubtitle,
  irAlternative,
  keptChoice,
  onTransport,
  isLockedCommand,
  nameTaken,
  overRemoteLimit,
  REMOTE_COMMANDS_MAX,
  sendsByCode,
  searchDevices,
  shownDevices,
  movedDeviceOrder,
  powerState,
  stateDetails,
  transportBadge,
  commandTitle,
  haCommand,
  hiddenDevices,
  haDetails,
  haKind,
  unsentReason,
  deviceProperties,
  switchableDevices,
  transportChoices,
  type TransportChoice,
} from './devices';

const devices: readonly Device[] = inventoryFixture.devices;
const byId = (id: string): Device => devices.find((device) => device.id === id)!;
const [tv, player, projector, receiver, lamp] = ['2001', '2002', '2003', '2004', '2005'].map(byId);

describe('shownDevices', () => {
  it('leaves out the devices hidden from the Devices tab', () => {
    expect(shownDevices(devices)).not.toContain(projector);
    expect(shownDevices(devices)).toHaveLength(4);
    expect(hiddenDevices(devices)).toEqual([projector]);
  });
});

describe('overRemoteLimit', () => {
  const withCommands = (count: number, more: Partial<Device> = {}): Device => ({
    ...tv,
    commands: Array.from({ length: count }, (_, n) => ({ name: `C${n}` })),
    ...more,
  });

  it('starts at the first command a remote’s page leaves out', () => {
    expect(overRemoteLimit(withCommands(REMOTE_COMMANDS_MAX))).toBe(false);
    expect(overRemoteLimit(withCommands(REMOTE_COMMANDS_MAX + 1))).toBe(true);
  });

  it('leaves out a device hidden on the remote, which has no page there', () => {
    expect(overRemoteLimit(withCommands(300, { hideOnRemote: true }))).toBe(false);
  });
});

describe('movedDeviceOrder', () => {
  const shown = shownDevices(devices);
  // Shown: TV, Media Player, Receiver, Lamp. Projector (2003) is hidden between Player and Receiver.

  it('moves a device up beside the shown device above it', () => {
    expect(movedDeviceOrder(devices, shown, 1, -1)).toEqual([
      '2002',
      '2001',
      '2003',
      '2004',
      '2005',
    ]);
  });

  it('moves a device down past a hidden device, beside the shown device below it', () => {
    // Not merely after the hidden Projector, which would leave the shown order unchanged.
    expect(movedDeviceOrder(devices, shown, 1, 1)).toEqual([
      '2001',
      '2003',
      '2004',
      '2002',
      '2005',
    ]);
  });

  it('moves a device up past a hidden device, beside the shown device above it', () => {
    expect(movedDeviceOrder(devices, shown, 2, -1)).toEqual([
      '2001',
      '2004',
      '2002',
      '2003',
      '2005',
    ]);
  });

  it('has no move past either end', () => {
    expect(movedDeviceOrder(devices, shown, 0, -1)).toBeNull();
    expect(movedDeviceOrder(devices, shown, shown.length - 1, 1)).toBeNull();
  });
});

describe('device page header', () => {
  const tv: Device = {
    id: '1',
    name: 'TV',
    type: 'IR',
    manufacturer: 'Acme',
    model: 'P1',
    commands: [],
  };
  const hidden: Device = { ...tv, id: '2', name: 'Old', hideInDevicesTab: true };
  const plain: Device = { id: '3', name: 'Box', type: 'HTTP', commands: [] };

  it('gives how a device is controlled, then its maker and model when it has them', () => {
    expect(deviceProperties(tv)).toBe('IR · Acme · P1');
    expect(deviceProperties(plain)).toBe('Network');
  });

  it('offers the devices of the Devices tab, and the one shown even when hidden', () => {
    expect(switchableDevices([tv, hidden, plain], tv)).toEqual([tv, plain]);
    expect(switchableDevices([tv, hidden, plain], hidden)).toEqual([tv, hidden, plain]);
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

  it('says how far a cover is open, whose source reports a position and no power', () => {
    const cover: Device = {
      id: '16',
      name: 'Blind',
      type: 'HomeAssistant',
      group: 'cover',
      commands: [],
    };
    const at = (level: number | null, more: Partial<DeviceStateEntry> = {}): DeviceStateEntry => ({
      ...deviceStateOnFixture,
      power: 'unknown',
      input: null,
      level,
      ...more,
    });
    const shown = (state: DeviceStateEntry) => [
      powerState(state, cover)?.label,
      ...stateDetails(state, true, cover),
    ];

    expect(shown(at(0))).toEqual(['Closed']);
    expect(powerState(at(0), cover)?.tone).toBe('inactive');
    expect(shown(at(0.37))).toEqual(['Open', '37%']);
    expect(powerState(at(0.37), cover)?.tone).toBe('live');
    expect(shown(at(1))).toEqual(['Open']);
    // Barely open or almost open is neither "Closed" nor fully open.
    expect(shown(at(0.004))).toEqual(['Open', '1%']);
    expect(shown(at(0.998))).toEqual(['Open', '99%']);
    expect(deviceSubtitle(cover, at(0.37))).toBe('Open · 37% · 0 commands');

    // Without a position, or out of its source's sight, it stays unknown.
    expect(shown(at(null))).toEqual(['State unknown']);
    expect(shown(at(null, { level: undefined }))).toEqual(['State unknown']);
    expect(shown(at(0.37, { available: false }))).toEqual(['State unknown']);
    // A source that does say on or off is believed.
    expect(powerState(at(0.37, { power: 'on' }), cover)?.label).toBe('On');
    // Only a cover's level is a position: a light's is its brightness.
    expect(powerState(at(0.37), { group: 'light' })?.label).toBe('State unknown');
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

  describe('commandNetTransport', () => {
    const httpDev: Device = { id: '4', name: 'AVR HTTP', type: 'HTTP', commands: [] };
    const tcpDev: Device = { id: '5', name: 'AVR TCP', type: 'TCP', commands: [] };

    it('resolves http and tcp on standalone and combined devices', () => {
      expect(commandNetTransport(httpDev, { name: 'PowerOn' })).toBe('http');
      expect(commandNetTransport(tcpDev, { name: 'PowerOn' })).toBe('tcp');
      expect(commandNetTransport(combined, { name: 'Get', transport: 'http' })).toBe('http');
      expect(commandNetTransport(combined, { name: 'Send', transport: 'tcp' })).toBe('tcp');
      expect(commandNetTransport(combined, { name: 'Default' })).toBe('tcp');
      expect(commandNetTransport(combined, { name: 'Odd', transport: 'zigbee' })).toBe('tcp');
    });

    it('returns null for non-network commands', () => {
      expect(commandNetTransport(irTv, { name: 'Mute', raw: PRONTO })).toBeNull();
      expect(commandNetTransport(stick, { name: 'Home' })).toBeNull();
      expect(commandNetTransport(combined, { name: 'Home', transport: 'bt' })).toBeNull();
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

    it('finds another command of a device with the name, case ignored as the Hub does', () => {
      const tv = { ...irTv, commands: [mute, power] };
      expect(nameTaken(tv, mute, ' Power ')).toBe(true);
      expect(nameTaken(tv, mute, 'power')).toBe(true);
      expect(nameTaken(tv, mute, 'Mute ')).toBe(false);
      expect(nameTaken(tv, mute, 'MUTE')).toBe(false);
    });

    it('compares names as the Hub cleans them, folding A to Z only', () => {
      const tv = { ...irTv, commands: [mute, power, { id: 'c_3', name: 'Écran' }] };
      expect(nameTaken(tv, mute, 'Power>')).toBe(true);
      expect(nameTaken(tv, mute, '<POWER>')).toBe(true);
      expect(nameTaken(tv, mute, 'Pow\u0001er\u007f')).toBe(true);
      expect(nameTaken(tv, mute, 'écran')).toBe(false);
      expect(nameTaken(tv, mute, 'ÉCRAN')).toBe(true);
    });

    it('does not check a name left as it opened, so a stored pair can be saved', () => {
      const twin = { id: 'c_9', name: 'Power' };
      expect(nameTaken({ ...irTv, commands: [power, twin] }, twin, 'Power')).toBe(false);
      expect(nameTaken({ ...irTv, commands: [power, twin] }, twin, 'POWER')).toBe(true);
    });

    it('knows a command without an id by its stored name', () => {
      const tv = { ...irTv, commands: ['power', 'Mute'] };
      expect(nameTaken(tv, { name: 'power' }, 'Power')).toBe(false);
      expect(nameTaken(tv, { name: 'Mute' }, 'POWER')).toBe(true);
    });

    it('takes the slot on a combined device, as the Hub tells them apart', () => {
      const home = { id: 'c_3', name: 'Home', transport: 'bt' };
      const play = { id: 'c_4', name: 'Play', transport: 'tcp' };
      const receiver = { ...combined, commands: [home, play] };
      expect(nameTaken(receiver, play, 'HOME')).toBe(false);
      expect(nameTaken(receiver, { id: 'c_5', name: 'Back', transport: 'bt' }, 'home')).toBe(true);
      // http and tcp are two slots, though both show as Network.
      expect(nameTaken(receiver, { id: 'c_6', name: 'Stop', transport: 'http' }, 'play')).toBe(
        false,
      );
      // A command without a transport sits on the device's first.
      expect(nameTaken(receiver, { id: 'c_7', name: 'Stop' }, 'Play')).toBe(true);
    });

    it('keeps a sequence in its own slot', () => {
      const movie = { id: 'c_1', name: 'Movie', transport: 'macro', macroSteps: [] };
      const receiver = { ...combined, commands: [movie] };
      expect(nameTaken(receiver, { id: 'c_2', name: 'Play', transport: 'tcp' }, 'movie')).toBe(
        false,
      );
      expect(nameTaken(receiver, { id: 'c_3', name: 'Show', transport: 'macro' }, 'movie')).toBe(
        true,
      );
    });

    it('puts the commands of transports the device no longer lists in one slot', () => {
      const a = { id: 'c_1', name: 'A', transport: 'tcp' };
      const b = { id: 'c_2', name: 'B', transport: 'mqtt' };
      const box = { ...combined, transports: ['ir', 'http'], commands: [a, b] };
      expect(nameTaken(box, b, 'a')).toBe(true);
      expect(nameTaken(box, { id: 'c_3', name: 'C', transport: 'http' }, 'A')).toBe(false);
    });

    it('takes the plugin each command resolves to', () => {
      const bar = {
        ...combined,
        transports: ['plugin'],
        plugin: 'samsung-tv',
        commands: [
          { id: 'c_1', name: 'Mute', transport: 'plugin', plugin: 'samsung-tv' },
          { id: 'c_2', name: 'Play', transport: 'plugin', raw: 'PLUGIN:sonos:play' },
        ],
      };
      const fromDevice = { id: 'c_3', name: 'Up', transport: 'plugin' };
      const fromCode = { id: 'c_4', name: 'Down', transport: 'plugin', raw: 'PLUGIN:roku:down' };
      expect(nameTaken(bar, fromDevice, 'mute')).toBe(true);
      expect(nameTaken(bar, fromCode, 'Play')).toBe(false);
      expect(nameTaken(bar, fromDevice, 'Play')).toBe(false);
    });

    it('takes a plugin command whose plugin is unknown as in every plugin’s slot', () => {
      const bar = {
        ...combined,
        transports: ['plugin'],
        commands: [{ id: 'c_1', name: 'Mute', transport: 'plugin', plugin: 'sonos' }],
      };
      expect(nameTaken(bar, { id: 'c_2', name: 'Up', transport: 'plugin' }, 'Mute')).toBe(true);
    });

    it('keeps the plugin out of the other transports’ slots', () => {
      const receiver = {
        ...combined,
        commands: [{ id: 'c_1', name: 'Home', transport: 'bt', plugin: 'roku' }],
      };
      const back = { id: 'c_2', name: 'Back', transport: 'bt', plugin: 'sonos' };
      expect(nameTaken(receiver, back, 'Home')).toBe(true);
    });
  });

  describe('sendsByCode', () => {
    it('is true of an infrared device that is not Combined', () => {
      expect(sendsByCode(irTv)).toBe(true);
      expect(sendsByCode(stick)).toBe(false);
      expect(sendsByCode({ ...combined, transports: ['ir'] })).toBe(false);
    });
  });

  describe('commandPlugin', () => {
    it('takes the command’s plugin, the one its code names, else the device’s', () => {
      const bar = { ...combined, plugin: 'plugin:samsung-tv' };
      expect(commandPlugin(bar, { name: 'A', plugin: 'sonos' })).toBe('sonos');
      expect(commandPlugin(bar, { name: 'B', keyCode: 'PLUGIN:roku:up' })).toBe('roku');
      expect(commandPlugin(bar, { name: 'B', raw: 'PLUGIN:beta' })).toBe('beta');
      expect(commandPlugin(bar, { name: 'C' })).toBe('samsung-tv');
      expect(commandPlugin({ ...irTv, type: 'plugin:lg' }, { name: 'D' })).toBe('lg');
      expect(commandPlugin(irTv, { name: 'E' })).toBe('');
    });
  });

  describe('commandsEditable', () => {
    it('leaves a Home Assistant device’s commands to its catalog', () => {
      expect(commandsEditable({ ...irTv, type: 'HomeAssistant' })).toBe(false);
      expect(commandsEditable(receiver)).toBe(true);
    });
  });
});

describe('canConfirm', () => {
  const on = (device: Partial<Device>, command: Partial<DeviceCommand> = {}) =>
    canConfirm(
      { id: '1', name: 'Device', type: 'Television', commands: [], ...device },
      { name: 'Play', ...command },
    );

  it('follows the transport the command goes over', () => {
    expect(on({ type: 'BT' })).toBe(true);
    expect(on({ type: 'HTTP' })).toBe(true);
    expect(on({ type: 'HomeAssistant' })).toBe(true);
    expect(on({ plugin: 'demo-tv' })).toBe(true);
    expect(on({})).toBe(false);
    expect(on({ type: 'TCP' })).toBe(false);
    expect(on({ type: 'MQTT' })).toBe(false);
    // An infrared device's command that its code sends elsewhere.
    expect(on({}, { keyCode: 'HID:KEY_PLAY' })).toBe(true);
    expect(on({}, { keyCode: 'PLUGIN:demo-tv:Play' })).toBe(true);
  });

  it('follows the slot of a combined device’s command', () => {
    const combined = { type: 'Combined', transports: ['tcp', 'ir', 'http', 'bt'] };
    expect(on(combined, { transport: 'bt' })).toBe(true);
    expect(on(combined, { transport: 'http' })).toBe(true);
    expect(on(combined, { transport: 'ir' })).toBe(false);
    // None named: the first; one the device does not list: none.
    expect(on(combined)).toBe(false);
    expect(on(combined, { transport: 'plugin' })).toBe(false);
  });

  it('leaves out what gets no answer on a transport that has some', () => {
    expect(on({ type: 'BT' }, { keyCode: 'BLEADV:0201' })).toBe(false);
    expect(on({ type: 'BT' }, { keyCode: 'BT:SCRIPT:TAP Home' })).toBe(false);
    expect(on({ type: 'BT' }, { name: 'Connect' })).toBe(false);
    const infrared = { irKeyCode: '0000 006D', irWhen: 'use_ir' };
    expect(on({ plugin: 'demo-tv', config: { use_ir: true } }, infrared)).toBe(false);
  });

  it('confirms a sequence when one of its commands can be', () => {
    const device = {
      type: 'Combined',
      transports: ['ir', 'bt'],
      commands: [
        { name: 'Mute', transport: 'ir' },
        { name: 'Home', transport: 'bt' },
      ],
    };
    const macro = (...commands: string[]) => ({
      transport: 'macro',
      macroSteps: commands.map((command) => ({ type: 'command' as const, command })),
    });
    expect(on(device, macro('Mute', 'Home'))).toBe(true);
    expect(on(device, macro('Mute'))).toBe(false);
  });
});

describe('combined transports', () => {
  const tvBox: Device = {
    id: '4',
    name: 'TV',
    type: 'Combined',
    transports: ['plugin', 'ir', 'ha'],
    plugin: 'kodi',
    plugins: { kodi: { cec: '1' }, lgtv: { cec: false } },
    commands: [],
  };
  const choice = (transport: TransportChoice['transport'], plugin?: string): TransportChoice => ({
    transport,
    ...(plugin && { plugin }),
    label: '',
  });

  it('lists the device’s transports in its order, each plugin apart', () => {
    expect(transportChoices(tvBox)).toEqual([
      { transport: 'plugin', plugin: 'kodi', label: 'Plugin kodi' },
      { transport: 'plugin', plugin: 'lgtv', label: 'Plugin lgtv' },
      { transport: 'ir', label: 'IR' },
      { transport: 'ha', label: 'Home Assistant' },
    ]);
    // HTTP and TCP keep a chip each; a name the Hub does not know gets none.
    expect(
      transportChoices({ ...tvBox, transports: ['http', 'tcp', 'zigbee'] }).map((c) => c.transport),
    ).toEqual(['http', 'tcp']);
    expect(transportChoices({ ...tvBox, plugins: undefined })[0]).toEqual({
      transport: 'plugin',
      label: 'Plugin',
    });
    expect(transportChoices(tv)).toEqual([]);
  });

  it('puts a command on its own transport and plugin, or on the device’s first', () => {
    const play = { name: 'Play', transport: 'plugin', keyCode: 'PLUGIN:lgtv:play' };

    expect(commandPlugin(tvBox, play)).toBe('lgtv');
    expect(onTransport(tvBox, play, choice('plugin', 'lgtv'))).toBe(true);
    expect(onTransport(tvBox, play, choice('plugin', 'kodi'))).toBe(false);
    expect(onTransport(tvBox, { name: 'Mute' }, choice('plugin'))).toBe(true);
    expect(onTransport(tvBox, { name: 'Movie', transport: 'macro' }, choice('plugin'))).toBe(false);
    // A transport the device no longer lists puts the command in no slot of its chips.
    expect(onTransport(tvBox, { name: 'Ping', transport: 'mqtt' }, choice('plugin'))).toBe(false);
    expect(onTransport(tvBox, { name: 'Ping', transport: 'mqtt' }, choice('ir'))).toBe(false);
    expect(onTransport(tvBox, { name: 'Lights', transport: 'ha' }, choice('ha'))).toBe(true);
    expect(onTransport(tvBox, { name: 'Lights', transport: 'ha' }, choice('ir'))).toBe(false);
  });

  it('keeps a pick only while the device offers it among several', () => {
    const choices = transportChoices(tvBox);
    expect(keptChoice(choices, choice('plugin', 'lgtv'))).toBe(choices[1]);
    expect(keptChoice(choices, choice('mqtt'))).toBeNull();
    expect(keptChoice(choices, null)).toBeNull();
    expect(keptChoice(choices.slice(3), choice('ir'))).toBeNull();
  });

  it('reads an infrared alternative against its own plugin’s settings', () => {
    const input = {
      name: 'Input',
      transport: 'plugin',
      irKeyCode: 'G:NEC1:(5)()():3',
      irWhen: 'cec',
    };

    expect(irAlternative(tvBox, { ...input, plugin: 'kodi' })).toEqual({
      code: 'G:NEC1:(5)()():3',
      field: 'cec',
      on: true,
    });
    expect(irAlternative(tvBox, { ...input, plugin: 'lgtv' })?.on).toBe(false);
    expect(irAlternative({ ...tv, config: { cec: true } }, input)?.on).toBe(true);
    expect(irAlternative(tv, { ...input, irWhen: '' })).toBeNull();
    expect(irAlternative(tv, { ...input, irKeyCode: '' })).toBeNull();
    // A setting the Hub reads as off: "false" and "0" are off, "TRUE" on.
    const kodi = (cec: unknown): Device => ({ ...tvBox, plugins: { kodi: { cec } } });
    expect(irAlternative(kodi('false'), { ...input, plugin: 'kodi' })?.on).toBe(false);
    expect(irAlternative(kodi('0'), { ...input, plugin: 'kodi' })?.on).toBe(false);
    expect(irAlternative(kodi('TRUE'), { ...input, plugin: 'kodi' })?.on).toBe(true);
    // A plugin on the device with no settings of its own falls back on the device's.
    const roku: Device = { ...tvBox, plugin: 'plugin:roku', config: { cec: 1 } };
    expect(irAlternative(roku, { ...input, plugin: 'roku' })?.on).toBe(true);
    // The Hub refuses these before it reads the alternative: off the device, off its list, off
    // the plugin slot.
    expect(irAlternative({ ...tvBox, config: { cec: 1 } }, { ...input, plugin: 'roku' })).toEqual({
      code: 'G:NEC1:(5)()():3',
      field: 'cec',
      on: false,
    });
    expect(
      irAlternative({ ...tvBox, transports: ['ir', 'ha'] }, { ...input, plugin: 'kodi' })?.on,
    ).toBe(false);
    expect(irAlternative(tvBox, { ...input, plugin: 'kodi', transport: 'ir' })?.on).toBe(false);
    // A plugin other than the primary one is a key of `plugins` only, and is on the device.
    const both: Device = { ...tvBox, plugins: { kodi: { cec: false }, lgtv: { cec: true } } };
    expect(irAlternative(both, { ...input, plugin: 'lgtv' })?.on).toBe(true);
    // A device listing `plugin` with no plugin at all has none for the command either.
    const bare: Device = {
      ...tvBox,
      transports: ['plugin', 'ir'],
      plugin: undefined,
      plugins: undefined,
      config: { cec: true },
    };
    expect(irAlternative(bare, input)?.on).toBe(false);
    expect(commandDetails(tvBox, { ...input, plugin: 'kodi' })).toEqual([
      'Sent as infrared: cec is on',
    ]);
  });
});

describe('Home Assistant commands', () => {
  const lights = haLightsFixture;
  const combined = haCombinedFixture;
  const devices = [lights, combined];
  const [toggle, dim, brightness, scene, colour] = lights.commands as DeviceCommand[];
  const [powerOn, ha, dimmer] = combined.commands as DeviceCommand[];

  it('finds the command a Combined device’s ha command points at, by device and key', () => {
    expect(haCommand(lights, toggle, [])).toBe(toggle);
    expect(haCommand(combined, ha, devices)).toBe(toggle);
    expect(haCommand(combined, dimmer, devices)).toBe(brightness);
    // Not a Home Assistant command, a target that is not here, a key the device lacks.
    expect(haCommand(combined, powerOn, devices)).toBeNull();
    expect(haCommand(combined, ha, [])).toBeNull();
    expect(haCommand(combined, { ...ha, ha: { device: '21', key: 'gone' } }, devices)).toBeNull();
    expect(haCommand(combined, { ...ha, ha: { device: '30', key: 'toggle' } }, devices)).toBeNull();
  });

  it('gives each its control, a press without one, and unknown for another', () => {
    expect([toggle, dim, brightness, scene, colour].map((c) => haKind(lights, c, []))).toEqual([
      'switch',
      'button',
      'slider',
      'select',
      'unknown',
    ]);
    expect(haKind(lights, { name: 'Old' }, [])).toBe('button');
    expect(haKind(combined, dimmer, devices)).toBe('slider');
    expect(haKind(combined, powerOn, devices)).toBeNull();
  });

  it('sends no slider or select without a value, and no control it does not know', () => {
    expect(unsentReason(lights, toggle, [])).toBeNull();
    expect(unsentReason(lights, dim, [])).toBeNull();
    expect(unsentReason(lights, brightness, [])).toBe('devices.ha_needs_value');
    expect(unsentReason(lights, scene, [])).toBe('devices.ha_needs_value');
    expect(unsentReason(lights, colour, [])).toBe('devices.ha_unknown_kind');
    expect(unsentReason(combined, dimmer, devices)).toBe('devices.ha_needs_value');
    // Without the list, a Combined device's ha command is sent as before: the Hub decides.
    expect(unsentReason(combined, dimmer, [])).toBeNull();
    expect(unsentReason(combined, powerOn, devices)).toBeNull();
  });

  it('finds a command by the label it is shown with, as well as by its name', () => {
    const found = (query: string) =>
      searchDevices([lights, combined], query).commands.map(({ device, command }) =>
        commandTitle(device, command, devices),
      );
    // "Dim +" by its label, and the Combined device's "Dimmer", shown as its target's label.
    expect(found('dim')).toEqual(['Dim +', 'Brightness']);
    expect(found('brightnessup')).toEqual(['Dim +']);
    // A Combined device's ha command, by its target's label; the list it searches may leave
    // that device out, as the Devices tab leaves out hidden ones.
    expect(
      searchDevices([combined], 'toggle', devices).commands.map(({ command }) => command.name),
    ).toEqual(['Lights']);
  });

  it('shows the label and the control, and why a tap does not send', () => {
    expect(commandTitle(lights, dim, [])).toBe('Dim +');
    expect(commandTitle(combined, ha, devices)).toBe('Toggle');
    expect(commandTitle(combined, powerOn, devices)).toBe('PowerOn');
    expect(commandTitle(lights, { name: 'Bare' }, [])).toBe('Bare');
    expect(haDetails(lights, toggle, [])).toEqual(['Switch']);
    expect(haDetails(lights, brightness, [])).toEqual([
      'Slider',
      'Takes a value: sent from a remote key or an activity step that sets one.',
    ]);
    expect(haDetails(lights, colour, [])).toEqual(['A control this app cannot send yet.']);
    expect(haDetails(lights, { name: 'Old' }, [])).toEqual([]);
    expect(haDetails(combined, powerOn, devices)).toEqual([]);
  });
});
