import { describe, expect, it } from 'vitest';
import type { InstalledPlugin } from '../../../lib/services/types';
import { runningPlugin } from '../../../test/fixtures/plugins';
import {
  BT_COMMANDS,
  choosePlugin,
  deviceRequest,
  draftErrors,
  dropRemovedPlugins,
  missingPlugin,
  MQTT_COMMANDS,
  newDeviceDraft,
  togglePlugin,
  type DeviceDraft,
} from './draft';

/** The demo TV plugin, with settings of each kind and default commands. */
const tvPlugin: InstalledPlugin = {
  ...runningPlugin,
  manifest: { ...runningPlugin.manifest, author: 'Example' },
  device_definition: {
    device_type: 'demotv',
    display_name: 'Demo TV',
    config_fields: [
      { key: 'host', label: 'Host', type: 'string' },
      { key: 'port', label: 'Port', type: 'number', default: 8002 },
      { key: 'use_ir', label: 'Use IR', type: 'boolean', default: 'true' },
    ],
    default_commands: [{ name: 'PowerOn' }, { name: 'Home', keyCode: 'PLUGIN:demo-tv:home' }],
  },
};

const wakePlugin: InstalledPlugin = {
  ...tvPlugin,
  id: 'demo-wol',
  name: 'Demo Wake',
  device_definition: {
    device_type: 'wol',
    config_fields: [{ key: 'mac', type: 'string' }],
    default_commands: [{ name: 'PowerOn' }],
  },
};

const typed = (fields: Partial<DeviceDraft>): DeviceDraft => ({
  ...newDeviceDraft(),
  name: ' Living TV ',
  manufacturer: ' LG ',
  model: 'C2',
  ...fields,
});

describe('draftErrors', () => {
  it('asks for a name, a maker and a model', () => {
    expect(draftErrors({ ...newDeviceDraft(), kind: 'IR', name: '  ' })).toEqual({
      name: 'device_new.name_required',
      manufacturer: 'device_new.manufacturer_required',
      model: 'device_new.model_required',
    });
    expect(draftErrors(typed({ kind: 'IR' }))).toEqual({});
  });

  it('refuses a name the Hub would cut', () => {
    expect(draftErrors(typed({ kind: 'IR', name: 'a'.repeat(254) + 'é' }))).toEqual({
      name: 'device_new.name_too_long',
    });
    // Sent without its outer spaces.
    expect(draftErrors(typed({ kind: 'IR', name: ` ${'a'.repeat(255)} ` }))).toEqual({});
  });

  it('lets a plugin device take its plugin’s maker and model', () => {
    expect(draftErrors({ ...newDeviceDraft(), kind: 'plugin', name: 'TV' })).toEqual({});
  });

  it('asks a Combined device for a transport, and a plugin for its plugin transport', () => {
    expect(draftErrors(typed({ kind: 'Combined' }))).toEqual({
      transports: 'device_new.transports_required',
    });
    expect(draftErrors(typed({ kind: 'Combined', transports: ['ir', 'plugin'] }))).toEqual({
      plugins: 'device_new.plugin_required',
    });
  });
});

describe('plugin settings', () => {
  it('come with the plugin chosen, which names an unnamed device', () => {
    const draft = newDeviceDraft();
    choosePlugin(draft, tvPlugin);

    expect(draft).toMatchObject({
      kind: 'plugin',
      name: 'Demo TV',
      plugins: ['demo-tv'],
      config: { 'demo-tv': { host: '', port: '8002', use_ir: true } },
    });
  });

  it('of a Combined device follow the plugins ticked, keeping what was typed', () => {
    const draft = typed({ kind: 'Combined', transports: ['plugin'] });
    togglePlugin(draft, tvPlugin, true);
    draft.config['demo-tv'].host = '10.0.0.9';
    togglePlugin(draft, tvPlugin, false);
    togglePlugin(draft, tvPlugin, true);

    expect(draft.plugins).toEqual(['demo-tv']);
    expect(draft.config['demo-tv'].host).toBe('10.0.0.9');
  });

  it('of a Combined device lose the plugin unticked, the others kept', () => {
    const draft = typed({ kind: 'Combined', transports: ['plugin'] });
    togglePlugin(draft, tvPlugin, true);
    togglePlugin(draft, wakePlugin, true);
    togglePlugin(draft, tvPlugin, false);

    expect(draft.plugins).toEqual(['demo-wol']);
  });
});

describe('missingPlugin', () => {
  it('names a plugin the device would be sent with that is no longer installed', () => {
    const device = typed({ kind: 'plugin', plugins: ['demo-tv'] });
    expect(missingPlugin(device, [tvPlugin])).toBeUndefined();
    expect(missingPlugin(device, [wakePlugin])).toBe('demo-tv');

    const combined = typed({
      kind: 'Combined',
      transports: ['ir', 'plugin'],
      plugins: ['demo-tv'],
    });
    expect(missingPlugin(combined, [wakePlugin])).toBe('demo-tv');
    // Without its plugin transport, a Combined device is sent without its plugins.
    expect(missingPlugin({ ...combined, transports: ['ir'] }, [wakePlugin])).toBeUndefined();
  });

  it('are unticked from a Combined device, not taken from a plugin device', () => {
    const combined = typed({ kind: 'Combined', plugins: ['demo-tv', 'demo-wol'] });
    dropRemovedPlugins(combined, [wakePlugin]);
    expect(combined.plugins).toEqual(['demo-wol']);

    const device = typed({ kind: 'plugin', plugins: ['demo-tv'] });
    dropRemovedPlugins(device, [wakePlugin]);
    expect(device.plugins).toEqual(['demo-tv']);
  });
});

describe('deviceRequest', () => {
  const plugins = [tvPlugin, wakePlugin];

  it('sends an infrared, HTTP or TCP device bare: its codes and connection come next', () => {
    for (const kind of ['IR', 'HTTP', 'TCP'] as const) {
      expect(deviceRequest(typed({ kind, icon: 'receiver' }), plugins)).toEqual({
        name: 'Living TV',
        manufacturer: 'LG',
        model: 'C2',
        icon: 'receiver',
        type: kind,
      });
    }
  });

  it('gives a Bluetooth device its HID keys', () => {
    const request = deviceRequest(typed({ kind: 'BT' }), plugins);

    expect(request.type).toBe('BT');
    expect(request.commands).toHaveLength(BT_COMMANDS.length);
    expect(request.commands?.[0]).toEqual({
      name: 'Power',
      keyCode: 'HID:01:0081',
      raw: 'HID:01:0081',
    });
  });

  it('gives an MQTT device its topic and one pulse per command', () => {
    const request = deviceRequest(typed({ kind: 'MQTT' }), plugins);

    expect(request).toMatchObject({
      type: 'MQTT',
      mqttEnabled: true,
      mqttTopic: '{base_topic}/button/living_tv/{command}',
      mqttPulseMs: 1000,
    });
    expect(request.commands?.map((command) => command.raw)).toEqual(
      MQTT_COMMANDS.map((name) => `G:MQTT:${name}`),
    );
  });

  it('gives a plugin device its settings, its commands, and the plugin’s maker and model', () => {
    const draft = { ...newDeviceDraft(), name: 'TV' };
    choosePlugin(draft, tvPlugin);
    draft.config['demo-tv'].host = '10.0.0.9';

    expect(deviceRequest(draft, plugins)).toEqual({
      name: 'TV',
      manufacturer: 'Example',
      model: 'demotv',
      icon: 'tv',
      type: 'plugin:demo-tv',
      plugin: 'demo-tv',
      config: { host: '10.0.0.9', port: 8002, use_ir: true },
      commands: [
        { name: 'PowerOn', keyCode: 'PLUGIN:demo-tv:PowerOn', raw: 'PLUGIN:demo-tv:PowerOn' },
        { name: 'Home', keyCode: 'PLUGIN:demo-tv:home', raw: 'PLUGIN:demo-tv:home' },
      ],
    });
  });

  it('gives a Combined device its transports in the order ticked and each plugin’s part', () => {
    const draft = typed({ kind: 'Combined', transports: ['plugin', 'ir', 'mqtt'] });
    togglePlugin(draft, tvPlugin, true);
    togglePlugin(draft, wakePlugin, true);
    draft.config['demo-wol'].mac = 'AA:BB';

    const request = deviceRequest(draft, plugins);

    expect(request).toMatchObject({
      type: 'Combined',
      transports: ['plugin', 'ir', 'mqtt'],
      plugin: 'demo-tv',
      config: { host: '', port: 8002, use_ir: true },
      plugins: {
        'demo-tv': { host: '', port: 8002, use_ir: true },
        'demo-wol': { mac: 'AA:BB' },
      },
      mqttTopic: '{base_topic}/button/living_tv/{command}',
    });
    expect(
      request.commands?.map(({ name, transport, plugin }) => [name, transport, plugin]),
    ).toEqual([
      ['PowerOn', 'plugin', 'demo-tv'],
      ['Home', 'plugin', 'demo-tv'],
      ['PowerOn', 'plugin', 'demo-wol'],
    ]);
  });

  it('keeps a plugin’s sequence one on a Combined device, its steps tied to that plugin', () => {
    const sequencePlugin: InstalledPlugin = {
      ...wakePlugin,
      device_definition: {
        device_type: 'wol',
        default_commands: [
          { name: 'PowerOn' },
          {
            name: 'Wake',
            transport: 'macro',
            macroSteps: [
              { type: 'command', command: 'PowerOn', stopOnError: true },
              { type: 'delay', delay: 500 },
            ],
          },
        ],
      },
    };
    const draft = typed({ kind: 'Combined', transports: ['plugin'] });
    togglePlugin(draft, tvPlugin, true);
    togglePlugin(draft, sequencePlugin, true);

    expect(deviceRequest(draft, [tvPlugin, sequencePlugin]).commands?.at(-1)).toEqual({
      name: 'Wake',
      transport: 'macro',
      macroSteps: [
        {
          type: 'command',
          command: 'PowerOn',
          stopOnError: true,
          transport: 'plugin',
          plugin: 'demo-wol',
        },
        { type: 'delay', delay: 500 },
      ],
    });
  });

  it('leaves a Combined device without its plugin transport free of plugins', () => {
    const draft = typed({ kind: 'Combined', transports: ['ir', 'tcp'] });
    togglePlugin(draft, tvPlugin, true);

    const request = deviceRequest(draft, plugins);

    expect(request.plugin).toBeUndefined();
    expect(request.plugins).toBeUndefined();
    expect(request.commands).toBeUndefined();
  });

  it('includes controlPort on IR and Combined IR devices when customized', () => {
    expect(deviceRequest(typed({ kind: 'IR', controlPort: 8 }), plugins)).toMatchObject({
      type: 'IR',
      controlPort: 8,
    });
    expect(
      deviceRequest(
        typed({ kind: 'Combined', transports: ['ir', 'tcp'], controlPort: 0x21 }),
        plugins,
      ),
    ).toMatchObject({
      type: 'Combined',
      controlPort: 0x21,
    });
    expect(
      deviceRequest(typed({ kind: 'Combined', transports: ['tcp'], controlPort: 8 }), plugins),
    ).not.toHaveProperty('controlPort');
  });
});
