import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import {
  autoPower,
  btIdValue,
  deviceForm,
  deviceKinds,
  formChanges,
  formProblem,
  orderedTransports,
  powerMode,
  powerModeSteps,
} from './device-form';

const [tv, player, projector, receiver, lamp] = inventoryFixture.devices as Device[];

const plugged: Device = {
  id: '2006',
  name: 'Streamer',
  type: 'plugin:roku-ecp',
  plugin: 'roku-ecp',
  config: { ip_address: '192.0.2.20', port: 8060 },
  commands: [{ name: 'Home', keyCode: 'PLUGIN:roku-ecp:Home' }],
};

/** The form of `device` with `edit` applied, and what a save of it sends. */
function edited(device: Device, edit: (form: ReturnType<typeof deviceForm>) => void) {
  const form = deviceForm(device);
  edit(form);
  return formChanges(device, form);
}

describe('deviceForm', () => {
  it('shows the values the Hub uses when it stores none', () => {
    const form = deviceForm(player);

    expect(form.pressMinRepeats).toBe(3);
    expect(form.repeatPerHold).toBe(false);
    expect(form.btReconnectDelaySec).toBe(2);
    expect(form.btReconnectDurationSec).toBe(60);
    expect(form.btAutoReconnect).toBe(true);
    expect(form.controlPort).toBe(7);
    expect(form.stateSource).toBe('assumed');
    expect(form.interDeviceDelay).toBe(500);
    expect(form.interKeyDelay).toBe(100);
    expect(form.holdInterKeyDelay).toBe(200);
    expect(form.powerOnDelay).toBe(1500);
    expect(deviceForm({ ...player, btReconnectDelaySec: 0 }).btReconnectDelaySec).toBe(0);
  });

  it.each([
    ['without a device', '0', undefined],
    ["with another device's id", '2002', '2002'],
  ])('reads a power step stored %s as a step of the device', (_, onId, offId) => {
    const migrated: Device = {
      ...tv,
      powerOnSequence: [{ type: 'Command', command: 'PowerOn', deviceId: onId }],
      powerOffSequence: [{ type: 'Command', command: 'PowerOff', deviceId: offId }],
    };
    const form = deviceForm(migrated);

    expect(form.powerMode).toBe('discrete');
    expect(form.powerOnSequence).toEqual([
      { type: 'Command', command: 'PowerOn', deviceId: '2001' },
    ]);
    expect(formChanges(migrated, form)).toEqual({});
  });

  it('reads a Bluetooth trigger stored in two fields, or in the older one-field form', () => {
    expect(
      deviceForm({ ...player, btTriggerDeviceId: '2001', btTriggerCommandName: 'PowerOn' })
        .btTrigger,
    ).toBe('2001:PowerOn');
    expect(deviceForm({ ...player, btTriggerCommandName: '2001:PowerOn' }).btTrigger).toBe(
      '2001:PowerOn',
    );
  });

  it('reads and sends the Bluetooth identity of a host', () => {
    expect(deviceForm(player)).toMatchObject({ btName: '', btVendorId: '', btProductId: '' });
    const identified = deviceForm({
      ...player,
      btVendorId: 0x000d,
      btProductId: 0xc52b,
      btName: 'Harmony TV',
    });
    expect(identified).toMatchObject({
      btName: 'Harmony TV',
      btVendorId: '0x000D',
      btProductId: '0xC52B',
    });
    expect(
      edited(player, (form) => {
        form.btName = '  Harmony TV  ';
        form.btVendorId = '0x000D';
        form.btProductId = '4660';
      }),
    ).toEqual({ btName: 'Harmony TV', btVendorId: 0x000d, btProductId: 4660 });
    const stored: Device = { ...player, btName: 'TV', btVendorId: 0x046d, btProductId: 0xc52b };
    expect(
      edited(stored, (form) => {
        form.btName = '';
        form.btVendorId = '';
        form.btProductId = '';
      }),
    ).toEqual({ btName: null, btVendorId: null, btProductId: null });
    expect(btIdValue('0x046D')).toBe(0x046d);
    expect(btIdValue(' 0Xffff ')).toBe(0xffff);
    expect(btIdValue('13')).toBe(13);
    expect(btIdValue('')).toBeNull();
    expect(btIdValue('0x10000')).toBeUndefined();
    expect(btIdValue('000D')).toBeUndefined();
    expect(btIdValue('70000')).toBeUndefined();
    expect(btIdValue('-1')).toBeUndefined();
  });

  it('refuses a Bluetooth name or id the Hub would refuse', () => {
    expect(formProblem(player, { ...deviceForm(player), btVendorId: '0x10000' })).toBe(
      'device_settings.bt_id_invalid',
    );
    expect(formProblem(player, { ...deviceForm(player), btProductId: 'xyz' })).toBe(
      'device_settings.bt_id_invalid',
    );
    expect(formProblem(player, { ...deviceForm(player), btName: 'a\nb' })).toBe(
      'device_settings.bt_name_invalid',
    );
    expect(formProblem(player, { ...deviceForm(player), btName: 'é'.repeat(32) })).toBe(
      'device_settings.bt_name_invalid',
    );
    expect(formProblem(player, { ...deviceForm(player), btName: 'é'.repeat(31) })).toBeNull();
    expect(formProblem(tv, { ...deviceForm(tv), btVendorId: 'xyz' })).toBeNull();
  });

  it('reads the settings of a plugin device and of each plugin of a combined device', () => {
    expect(deviceForm(plugged).pluginConfigs).toEqual({
      'roku-ecp': { ip_address: '192.0.2.20', port: 8060 },
    });
    const both = deviceForm({
      ...receiver,
      plugin: 'kodi',
      plugins: { kodi: { host: 'a' }, sonos: { host: 'b' } },
    });
    expect(both.plugins).toEqual(['kodi', 'sonos']);
    expect(both.pluginConfigs).toEqual({ kodi: { host: 'a' }, sonos: { host: 'b' } });
  });
});

describe('formChanges', () => {
  it.each([tv, player, projector, receiver, lamp, plugged])(
    'sends nothing for an untouched form of $name',
    (device) => {
      expect(formChanges(device, deviceForm(device))).toEqual({});
    },
  );

  it("sends nothing for power steps stored in the Hub's key order, or a name with spaces", () => {
    const stored: Device = {
      ...tv,
      name: ' TV ',
      powerOnSequence: [{ type: 'Command', command: 'PowerOn', deviceId: '2001' }],
      powerOffSequence: [{ type: 'Command', command: 'PowerOff', deviceId: '2001' }],
    };
    expect(formChanges(stored, deviceForm(stored))).toEqual({});
  });

  it('sends only what changed, names trimmed', () => {
    expect(
      edited(tv, (form) => {
        form.name = ' Living TV ';
        form.interKeyDelay = 150;
        form.holdInterKeyDelay = 0;
        form.pressMinRepeats = 0;
        form.repeatPerHold = true;
        form.controlPort = 2;
        form.hideOnRemote = true;
      }),
    ).toEqual({
      name: 'Living TV',
      interKeyDelay: 150,
      holdInterKeyDelay: 0,
      pressMinRepeats: 0,
      repeatPerHold: true,
      controlPort: 2,
      hideOnRemote: true,
    });
  });

  it('leaves out what the Hub refuses or ignores for the kind of device', () => {
    expect(
      edited(player, (form) => {
        form.controlPort = 2;
        form.pressMinRepeats = 5;
        form.repeatPerHold = true;
      }),
    ).toEqual({});
    // A Home Assistant device takes none of its catalog fields (docs/API.md 3.2).
    expect(
      edited(lamp, (form) => {
        form.name = 'Lamp 2';
        form.holdInterKeyDelay = 300;
        form.stateSource = 'probe';
        form.icon = 'fan';
      }),
    ).toEqual({ icon: 'fan' });
  });

  it('stores the steps of the power mode chosen, and none for Automatic', () => {
    expect(edited(tv, (form) => (form.powerMode = 'discrete'))).toEqual({
      powerOnSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOn' }],
      powerOffSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOff' }],
    });
    const toggled = { ...tv, powerOnSequence: [], commands: [{ name: 'Power' }] };
    expect(edited(toggled, (form) => (form.powerMode = 'toggle'))).toEqual({
      powerOnSequence: [{ type: 'Command', deviceId: '2001', command: 'Power' }],
      powerOffSequence: [{ type: 'Command', deviceId: '2001', command: 'Power' }],
    });
    const discrete = {
      ...tv,
      powerOnSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOn' }],
      powerOffSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOff' }],
    };
    expect(edited(discrete, (form) => (form.powerMode = 'auto'))).toEqual({
      powerOnSequence: [],
      powerOffSequence: [],
    });
  });

  it('keeps the custom steps while another mode is tried, and sends them again', () => {
    const steps = [{ type: 'Command', deviceId: '2002', command: 'PowerToggle', hold: 2000 }];
    const custom = { ...player, powerOnSequence: steps, powerOffSequence: steps };

    expect(
      edited(custom, (form) => {
        form.powerMode = 'auto';
        form.powerMode = 'custom';
      }),
    ).toEqual({});
    expect(
      edited(custom, (form) => {
        form.powerOffSequence = [...form.powerOffSequence, { type: 'Delay', delay: 500 }];
      }),
    ).toEqual({
      powerOnSequence: steps,
      powerOffSequence: [...steps, { type: 'Delay', delay: 500 }],
    });
  });

  it('splits the Bluetooth trigger into its device and command, and clears it', () => {
    expect(
      edited(player, (form) => {
        form.btTrigger = '2001:Power:On';
        form.btReconnectDelaySec = 6;
        form.btAutoReconnect = false;
      }),
    ).toEqual({
      btTriggerDeviceId: '2001',
      btTriggerCommandName: 'Power:On',
      btReconnectDelaySec: 6,
      btAutoReconnect: 0,
    });
    const triggered = { ...player, btTriggerDeviceId: '2001', btTriggerCommandName: 'PowerOn' };
    expect(edited(triggered, (form) => (form.btTrigger = ''))).toEqual({
      btTriggerDeviceId: '',
      btTriggerCommandName: '',
    });
  });

  it('keeps the order of the stored transports and the plugins of a combined device', () => {
    expect(orderedTransports(['tcp', 'ir'], ['ir', 'mqtt', 'tcp'])).toEqual(['tcp', 'ir', 'mqtt']);
    expect(
      edited(receiver, (form) => {
        form.transports = ['ir', 'plugin', 'tcp'];
        form.plugins = ['kodi', 'sonos'];
        form.pluginConfigs = { kodi: { host: 'a' } };
      }),
    ).toEqual({
      transports: ['tcp', 'ir', 'plugin'],
      plugin: 'kodi',
      plugins: { kodi: { host: 'a' }, sonos: {} },
    });
  });

  it('takes a plugin transport off the list without dropping its plugins', () => {
    const withPlugin = {
      ...receiver,
      transports: ['tcp', 'plugin'],
      plugin: 'kodi',
      plugins: { kodi: { host: 'a' } },
    };
    expect(edited(withPlugin, (form) => (form.transports = ['tcp']))).toEqual({
      transports: ['tcp'],
    });
  });

  it("sends a plugin device's whole config when a setting changed", () => {
    expect(edited(plugged, (form) => (form.pluginConfigs['roku-ecp'].port = 8061))).toEqual({
      config: { ip_address: '192.0.2.20', port: 8061 },
    });
  });

  it('sends the state source with its probe target, and removes a target no longer used', () => {
    expect(
      edited(tv, (form) => {
        form.stateSource = 'probe';
        form.probeKind = 'tcp';
        form.probeHost = ' tv.local ';
        form.probePort = 8009;
      }),
    ).toEqual({ stateSource: 'probe', stateProbe: { host: 'tv.local', port: 8009 } });
    const probed: Device = {
      ...tv,
      stateSource: 'probe',
      stateProbe: { url: 'http://192.0.2.5/' },
    };
    expect(edited(probed, (form) => (form.stateSource = 'assumed'))).toEqual({
      stateSource: 'assumed',
      stateProbe: null,
    });
    // The receiver's own TCP connection is the default target: no stateProbe is stored.
    expect(edited(receiver, (form) => (form.stateSource = 'probe'))).toEqual({
      stateSource: 'probe',
    });
  });

  it('keeps a probe target stored under another source until the source or target changes', () => {
    const linked: Device = {
      ...player,
      stateSource: 'bt_link',
      stateProbe: { host: 'player.local', port: 80 },
    };
    expect(edited(linked, (form) => (form.name = 'Player'))).toEqual({ name: 'Player' });
    expect(edited(linked, (form) => (form.stateSource = 'assumed'))).toEqual({
      stateSource: 'assumed',
      stateProbe: null,
    });
  });
});

describe('inputs', () => {
  const listed: Device = { ...tv, inputs: [{ name: 'HDMI 1', command: 'Input HDMI 1' }] };

  it('sends the whole list once it changed, names trimmed and empty rows left out', () => {
    expect(edited(listed, () => {})).toEqual({});
    // Rows added and left empty, and spaces around a name, change nothing.
    expect(
      edited(listed, (form) => {
        form.inputs = [
          { name: ' HDMI 1 ', command: 'Input HDMI 1' },
          { name: '', command: '' },
        ];
      }),
    ).toEqual({});
    expect(
      edited(listed, (form) => {
        form.inputs.push({ name: 'TV ', command: 'PowerOn' });
      }),
    ).toEqual({
      inputs: [
        { name: 'HDMI 1', command: 'Input HDMI 1' },
        { name: 'TV', command: 'PowerOn' },
      ],
    });
    // An emptied list removes it.
    expect(edited(listed, (form) => (form.inputs = []))).toEqual({ inputs: [] });
  });

  it('never sends a Home Assistant device’s list, which Home Assistant gives', () => {
    const ha: Device = { ...lamp, inputs: [{ name: 'TV', command: 'Source' }] };
    expect(edited(ha, (form) => (form.inputs = []))).toEqual({});
    expect(formProblem(ha, { ...deviceForm(ha), inputs: [{ name: '', command: 'x' }] })).toBeNull();
  });

  it('saves the other settings of a device with an input its menu selects', () => {
    const menu: Device = {
      ...listed,
      inputs: [{ name: 'HDMI 1', command: 'Input HDMI 1' }, { name: 'HDMI 2' }],
      inputSwitching: { mode: 'current', open: 'Source', next: 'DirectionDown' },
    };
    const form = { ...deviceForm(menu), name: 'Den TV' };
    expect(formProblem(menu, form)).toBeNull();
    expect(edited(menu, (form) => (form.name = 'Den TV'))).toEqual({ name: 'Den TV' });
    // A list that did change goes whole; the Hub takes an empty command as none.
    expect(edited(menu, (form) => form.inputs.push({ name: 'TV', command: 'PowerOn' }))).toEqual({
      inputs: [
        { name: 'HDMI 1', command: 'Input HDMI 1' },
        { name: 'HDMI 2', command: '' },
        { name: 'TV', command: 'PowerOn' },
      ],
    });
  });

  it('keeps a list that breaks a rule from being saved', () => {
    const form = deviceForm(listed);
    form.inputs.push({ name: 'hdmi 1', command: 'PowerOn' });
    expect(formProblem(listed, form)).toBe('device_inputs.invalid');
  });
});

describe('formProblem', () => {
  const problem = (device: Device, edit: (form: ReturnType<typeof deviceForm>) => void) => {
    const form = deviceForm(device);
    edit(form);
    return formProblem(device, form);
  };

  it('has none for a device as the Hub stores it', () => {
    for (const device of [tv, player, receiver, lamp, plugged]) {
      expect(formProblem(device, deviceForm(device))).toBeNull();
    }
  });

  it('names what keeps the form from being saved', () => {
    expect(problem(tv, (form) => (form.name = '  '))).toBe('device_settings.name_required');
    expect(problem(receiver, (form) => (form.transports = []))).toBe(
      'device_settings.transport_required',
    );
    expect(problem(receiver, (form) => (form.transports = ['plugin']))).toBe(
      'device_settings.plugin_required',
    );
    expect(
      problem(tv, (form) => {
        form.powerMode = 'custom';
        form.powerOnSequence = [{ type: 'Command', deviceId: '2001', command: '' }];
      }),
    ).toBe('device_settings.step_command_required');
  });

  it('checks the probe target', () => {
    const probe = (edit: (form: ReturnType<typeof deviceForm>) => void) =>
      problem(tv, (form) => {
        form.stateSource = 'probe';
        edit(form);
      });

    expect(probe((form) => (form.probeKind = 'device'))).toBe(
      'device_settings.probe_target_required',
    );
    expect(
      probe((form) => {
        form.probeKind = 'tcp';
        form.probeHost = 'fe80::1';
      }),
    ).toBe('device_settings.probe_host_invalid');
    expect(
      probe((form) => {
        form.probeKind = 'tcp';
        form.probeHost = '192.0.2.5';
        form.probePort = 0;
      }),
    ).toBe('device_settings.probe_port_invalid');
    expect(
      probe((form) => {
        form.probeKind = 'url';
        form.probeUrl = 'https://tv.local/';
      }),
    ).toBe('device_settings.probe_url_invalid');
    expect(
      probe((form) => {
        form.probeKind = 'url';
        form.probeUrl = 'http://tv.local:8080/status';
      }),
    ).toBeNull();
  });
});

describe('power modes', () => {
  it('names what the Hub sends with no steps of the device', () => {
    expect(autoPower(tv)).toBe('discrete');
    expect(autoPower({ ...tv, commands: [{ name: 'PowerOn' }] })).toBe('discrete');
    expect(autoPower(player)).toBe('toggle');
    expect(autoPower(lamp)).toBe('none');
  });

  it('reads the mode the stored steps are', () => {
    const on = (command: string, extra = {}) => [
      { type: 'Command', deviceId: '2001', command, ...extra },
    ];
    expect(powerMode(tv, [], [])).toBe('auto');
    expect(powerMode(tv, on('PowerOn'), on('PowerOff'))).toBe('discrete');
    // A step that carries more than the mode stores, or names the command in another case, is
    // a custom step: a save keeps it as it is.
    expect(powerMode(tv, on('PowerOn', { hold: 500 }), on('PowerOff'))).toBe('custom');
    expect(powerMode(tv, on('PowerOn', { transport: 'ir' }), on('PowerOff'))).toBe('custom');
    expect(powerMode(tv, on('poweron'), on('PowerOff'))).toBe('custom');
  });

  it('reads the steps the legacy power dialog saves, with command ids, as the mode', () => {
    const on = { type: 'Command', command: 'PowerOn', deviceId: '2001' };
    const off = { type: 'Command', command: 'PowerOff', deviceId: '2001' };
    const ids: Device = {
      ...tv,
      commands: [
        { name: 'PowerOn', id: 'c_on' },
        { name: 'PowerOff', id: 'c_off' },
      ],
      powerOnSequence: [{ ...on, commandId: 'c_on' }],
      powerOffSequence: [{ ...off, commandId: 'c_off' }],
    };
    const form = deviceForm(ids);
    expect(form.powerMode).toBe('discrete');
    expect(formChanges(ids, form)).toEqual({});
    // A combined device's steps carry the command's transport too.
    const combined: Device = {
      ...receiver,
      commands: [
        { name: 'PowerOn', id: 'c_on_tcp', transport: 'tcp' },
        { name: 'PowerOn', id: 'c_on', transport: 'ir' },
        { name: 'PowerOff', id: 'c_off', transport: 'ir' },
      ],
      powerOnSequence: [{ ...on, deviceId: '2004', commandId: 'c_on', transport: 'ir' }],
      powerOffSequence: [{ ...off, deviceId: '2004', commandId: 'c_off', transport: 'ir' }],
    };
    expect(deviceForm(combined).powerMode).toBe('discrete');
    expect(edited(combined, (each) => (each.name = 'AV'))).toEqual({ name: 'AV' });
    // An id or a transport no command of that name has is a custom step.
    expect(
      deviceForm({ ...ids, powerOffSequence: [{ ...off, commandId: 'c_on' }] }).powerMode,
    ).toBe('custom');
    expect(
      deviceForm({
        ...combined,
        powerOffSequence: [{ ...off, deviceId: '2004', transport: 'tcp' }],
      }).powerMode,
    ).toBe('custom');
  });

  it("reads a plugin command's steps, with its plugin, as the mode", () => {
    const step = (command: string, plugin: string) => [
      {
        type: 'Command',
        command,
        commandId: command,
        transport: 'plugin',
        plugin,
        deviceId: '2004',
      },
    ];
    const plugged: Device = {
      ...receiver,
      transports: ['ir', 'plugin'],
      plugin: 'samsung-tv',
      commands: ['PowerOn', 'PowerOff'].map((name) => ({
        name,
        id: name,
        transport: 'plugin',
        plugin: 'samsung-tv',
      })),
      powerOnSequence: step('PowerOn', 'samsung-tv'),
      powerOffSequence: step('PowerOff', 'samsung-tv'),
    };
    expect(deviceForm(plugged).powerMode).toBe('discrete');
    expect(deviceForm({ ...plugged, powerOffSequence: step('PowerOff', 'kodi') }).powerMode).toBe(
      'custom',
    );
    // Steps as this app saves them name no plugin: they are the mode's steps still.
    const plain = (command: string) => [{ type: 'Command', command, deviceId: '2004' }];
    const saved = {
      ...plugged,
      powerOnSequence: plain('PowerOn'),
      powerOffSequence: plain('PowerOff'),
    };
    expect(deviceForm(saved).powerMode).toBe('discrete');
  });

  it('sends nothing for the stored mode chosen again after its steps were edited as custom', () => {
    const ids: Device = {
      ...tv,
      commands: [
        { name: 'PowerOn', id: 'c_on' },
        { name: 'PowerOff', id: 'c_off' },
      ],
      powerOnSequence: [
        { type: 'Command', command: 'PowerOn', commandId: 'c_on', deviceId: '2001' },
      ],
      powerOffSequence: [
        { type: 'Command', command: 'PowerOff', commandId: 'c_off', deviceId: '2001' },
      ],
    };
    expect(
      edited(ids, (form) => {
        form.powerMode = 'custom';
        form.powerOnSequence = [{ ...form.powerOnSequence[0], hold: 500 }];
        form.powerMode = 'discrete';
      }),
    ).toEqual({});
  });

  it('reads both sides of the stored steps, and a stored toggle', () => {
    const on = [{ type: 'Command', command: 'PowerOn', deviceId: '2001' }];
    const off = (extra = {}) => [
      { type: 'Command', command: 'PowerOff', deviceId: '2001', ...extra },
    ];
    expect(powerMode(tv, on, off({ transport: 'ir' }))).toBe('custom');
    expect(powerMode(tv, on, off({ hold: 500 }))).toBe('custom');
    const toggle = [{ type: 'Command', command: 'PowerToggle', deviceId: '2002' }];
    expect(
      deviceForm({ ...player, powerOnSequence: toggle, powerOffSequence: toggle }).powerMode,
    ).toBe('toggle');
  });

  it('keeps a stored step with a transport as it is', () => {
    const routed: Device = {
      ...tv,
      powerOnSequence: [{ type: 'Command', command: 'PowerOn', transport: 'ir', deviceId: '2001' }],
      powerOffSequence: [{ type: 'Command', command: 'PowerOff', deviceId: '2001' }],
    };
    expect(edited(routed, (form) => (form.name = 'Den TV'))).toEqual({ name: 'Den TV' });
  });

  it('offers a mode only with the commands it sends', () => {
    expect(powerModeSteps(tv, 'toggle')).toBeNull();
    expect(powerModeSteps(player, 'discrete')).toBeNull();
    expect(powerModeSteps(player, 'toggle')).toEqual({
      on: [{ type: 'Command', deviceId: '2002', command: 'PowerToggle' }],
      off: [{ type: 'Command', deviceId: '2002', command: 'PowerToggle' }],
    });
  });
});

describe('deviceKinds', () => {
  it('tells what the page shows for each kind of device', () => {
    expect(deviceKinds(tv)).toMatchObject({ ir: true, bluetooth: false, network: false });
    expect(deviceKinds(player)).toMatchObject({ ir: false, bluetooth: true });
    expect(deviceKinds(receiver)).toMatchObject({ combined: true, ir: true, network: true });
    expect(deviceKinds(lamp)).toMatchObject({ ha: true, ir: false });
  });
});
