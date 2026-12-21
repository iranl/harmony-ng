import { describe, expect, it, vi } from 'vitest';
import {
  badSetupFields,
  buildDeviceFromTemplate,
  fillPlaceholders,
  missingSetupFields,
  readTemplate,
  setupFields,
  setupValues,
  TemplateCatalog,
  templatePlaceholders,
  templateTransports,
  uniqueDeviceName,
  type DeviceTemplate,
} from './device-templates';
import type { PluginDeviceDefinition } from './types';

/** A template of the harmony-ng-plugins format (devices/README.md). Placeholder data. */
const template: DeviceTemplate = {
  schema: 1,
  name: 'Demo AVR',
  manufacturer: 'Demo',
  model: 'X1',
  icon: 'receiver',
  transports: {
    tcp: { label: 'Telnet', default: true, connection: { netHost: '{{host}}', netPort: 23 } },
    http: {
      label: 'HTTP',
      connection: {
        netHost: '{{host}}',
        netPort: '{{port}}',
        httpHeaders: [{ name: 'X-Auth-PSK', value: '{{psk}}' }],
      },
    },
    plugin: { id: 'demo-plug', config: { host: '{{host}}' }, default_commands: true },
    ir: { label: 'IR' },
  },
  setup: {
    message: 'Turn on network control.',
    fields: [
      { key: 'host', label: 'IP address', type: 'string', required: true },
      { key: 'port', label: 'Port', type: 'number', default: 8080 },
      { key: 'psk', label: 'Key', type: 'password' },
    ],
  },
  commands: [
    { name: 'PowerOn', transport: 'tcp', tcpPayload: 'PWON\\r' },
    { name: 'PowerOn', transport: 'http', httpPath: '/p?PWON' },
    { name: 'Status', transport: 'http', httpPath: '/s/{{host}}' },
  ],
};

const plugin: PluginDeviceDefinition = {
  device_type: 'demo',
  default_commands: [
    { name: 'Home', keyCode: 'PLUGIN:demo-plug:home' },
    { name: 'PowerOn', keyCode: 'PLUGIN:demo-plug:on' },
  ],
};

const index = {
  schema: 1,
  templates: [
    { id: 'demo-avr', name: 'Demo AVR', file: 'devices/demo-avr.json', transports: ['tcp'] },
    { id: 'odd', name: 'Odd', file: '../../etc/passwd' },
    { id: 'nameless', file: 'devices/nameless.json' },
  ],
};

const json = (body: unknown, status = 200) => new Response(JSON.stringify(body), { status });

describe('TemplateCatalog', () => {
  it('falls back to raw.githubusercontent, leaves odd entries out and asks for fresh copies', async () => {
    const download = vi.fn<typeof fetch>(async (url) =>
      String(url).startsWith('https://cdn.jsdelivr.net/') ? json('down', 503) : json(index),
    );
    const catalog = new TemplateCatalog(download);

    await expect(catalog.index()).resolves.toEqual([index.templates[0]]);
    expect(download.mock.calls.map(([url]) => url)).toEqual([
      'https://cdn.jsdelivr.net/gh/Harmony-NG/harmony-ng-plugins@main/devices/index.json',
      'https://raw.githubusercontent.com/Harmony-NG/harmony-ng-plugins/main/devices/index.json',
    ]);
    // jsDelivr keeps a file 7 days: without no-cache a template merged since stays hidden.
    for (const [, init] of download.mock.calls) {
      expect(init?.cache).toBe('no-cache');
      expect(init?.signal).toBeInstanceOf(AbortSignal);
    }
  });

  it('downloads a file once, and again after a failure', async () => {
    const download = vi
      .fn<typeof fetch>()
      .mockRejectedValueOnce(new TypeError('offline'))
      .mockRejectedValueOnce(new TypeError('offline'))
      .mockImplementation(async () => json(template));
    const catalog = new TemplateCatalog(download);

    await expect(catalog.template({ file: 'devices/demo-avr.json' })).rejects.toThrow('offline');
    await expect(catalog.template({ file: 'devices/demo-avr.json' })).resolves.toEqual(template);
    await catalog.template({ file: 'devices/demo-avr.json' });
    expect(download).toHaveBeenCalledTimes(3);
  });
});

describe('readTemplate', () => {
  it('takes schema 1 with a setup field for each placeholder', () => {
    expect(readTemplate(template)).toBe(template);
    expect(templatePlaceholders(template).sort()).toEqual(['host', 'port', 'psk']);
  });

  it('refuses a placeholder without a setup field, which would be posted empty', () => {
    expect(() => readTemplate({ ...template, setup: { fields: 'host' } })).toThrow(
      '{{host}} has no setup field',
    );
    expect(() =>
      readTemplate({
        ...template,
        commands: [{ name: 'X', transport: 'http', httpPath: '/{{zone}}' }],
      }),
    ).toThrow('{{zone}} has no setup field');
    expect(() => readTemplate({ ...template, schema: 2 })).toThrow('schema 1');
  });
});

describe('setup values', () => {
  it('trims all but a password, keeps the host of a URL, takes whole numbers only', () => {
    const withMore: DeviceTemplate = {
      ...template,
      setup: {
        fields: [
          ...(template.setup?.fields ?? []),
          { key: 'host', label: 'twice' },
          { key: 'port2', type: 'number', min: 1, max: 65535 },
        ],
      },
    };
    const values = setupValues(withMore, {
      host: ' http://10.0.0.5/api ',
      port: '8080.5',
      psk: ' k ',
      port2: '70000',
    });

    expect(values.host).toBe('10.0.0.5');
    expect(values.psk).toBe(' k ');
    expect(badSetupFields(withMore, values).map((field) => field.key)).toEqual(['port', 'port2']);
    expect(setupFields(withMore).filter((field) => field.key === 'host')).toHaveLength(1);
    for (const port of ['1e3', '0x50', '80abc']) {
      expect(setupValues(template, { host: 'h', port }).port).toBeNaN();
    }
  });

  it('gives the default to an empty field and reports the required ones left empty', () => {
    const values = setupValues(template, { host: '', port: '' });

    expect(values).toEqual({ host: '', port: 8080, psk: '' });
    expect(missingSetupFields(template, values).map((field) => field.key)).toEqual(['host']);
  });

  it.each([
    ['http://192.168.1.50:8080', '192.168.1.50'],
    ['192.168.1.50:8080', '192.168.1.50'],
    ['http://user:pw@kodi.local/jsonrpc', 'kodi.local'],
    ['user@10.0.0.7', '10.0.0.7'],
    ['http://[fe80::1]/', 'fe80::1'],
    ['[fe80::1]:8080', 'fe80::1'],
    ['fe80::1', 'fe80::1'],
  ])('keeps the host of %s', (typed, host) => {
    expect(setupValues(template, { host: typed }).host).toBe(host);
  });

  it.each([
    ['0', true],
    ['1', false],
    ['65535', false],
    ['65536', true],
  ])('takes a port of 1 to 65535 (%s)', (port, bad) => {
    expect(badSetupFields(template, setupValues(template, { host: 'h', port })).length > 0).toBe(
      bad,
    );
  });

  it('keeps only keys of word characters', () => {
    const fields = setupFields({
      ...template,
      setup: { fields: [{ key: 'a b' }, { key: 'a"b' }, { key: 'ok_1' }, 'x'] },
    });
    expect(fields.map((field) => field.key)).toEqual(['ok_1']);
  });
});

describe('fillPlaceholders', () => {
  it('fills only the values’ own keys, a whole placeholder keeping the value’s type', () => {
    expect(fillPlaceholders('{{constructor}}/{{toString}}', {})).toBe('/');
    expect(fillPlaceholders({ port: '{{port}}', path: '/{{port}}' }, { port: 8080 })).toEqual({
      port: 8080,
      path: '/8080',
    });
  });
});

describe('uniqueDeviceName', () => {
  it('numbers a name a device has already, case ignored', () => {
    expect(uniqueDeviceName('Sonos speaker', ['sonos speaker', 'Sonos speaker 2'])).toBe(
      'Sonos speaker 3',
    );
    expect(uniqueDeviceName('Kodi', ['Sonos'])).toBe('Kodi');
  });
});

describe('buildDeviceFromTemplate', () => {
  const values = setupValues(template, { host: '10.0.0.5', psk: 's3cret' });

  it('makes a Combined device in the template’s order, its placeholders filled', () => {
    const device = buildDeviceFromTemplate(
      template,
      ['http', 'tcp', 'plugin'],
      values,
      ' Den AVR ',
      plugin,
    );

    expect(device).toMatchObject({
      name: 'Den AVR',
      manufacturer: 'Demo',
      model: 'X1',
      icon: 'receiver',
      type: 'Combined',
      transports: ['tcp', 'http', 'plugin'],
      tcp: { netHost: '10.0.0.5', netPort: 23 },
      http: { netPort: 8080, httpHeaders: [{ name: 'X-Auth-PSK', value: 's3cret' }] },
      plugin: 'demo-plug',
      config: { host: '10.0.0.5' },
    });
    // The earlier transport keeps PowerOn; the plugin's defaults come at its place.
    expect(device.commands?.map((command) => [command.name, command.transport])).toEqual([
      ['PowerOn', 'tcp'],
      ['Status', 'http'],
      ['Home', 'plugin'],
    ]);
    expect(device.commands?.[1].httpPath).toBe('/s/10.0.0.5');
    expect(device.commands?.[2].raw).toBe('PLUGIN:demo-plug:home');
  });

  it('leaves out what the unticked transports need', () => {
    const device = buildDeviceFromTemplate(template, ['http'], values, '');

    expect(device.name).toBe('Demo AVR');
    expect(device.tcp).toBeUndefined();
    expect(device.plugin).toBeUndefined();
    expect(device.commands?.find((command) => command.name === 'PowerOn')?.httpPath).toBe(
      '/p?PWON',
    );
  });

  it('puts the plugin’s defaults at the plugin’s place in the transport order', () => {
    const commands = [{ name: 'home', transport: 'ir', keyCode: 'G:0xE0E07D82' }];
    const pluginBlock = { id: 'demo-plug', default_commands: true };
    for (const [transports, kept] of [
      [{ plugin: pluginBlock, ir: {} }, 'plugin'],
      [{ ir: {}, plugin: pluginBlock }, 'ir'],
    ] as const) {
      const device = buildDeviceFromTemplate(
        { ...template, transports, commands },
        ['plugin', 'ir'],
        {},
        '',
        plugin,
      );
      const home = device.commands?.filter((command) => command.name.toLowerCase() === 'home');
      expect(home?.map((command) => command.transport)).toEqual([kept]);
    }
  });

  it('keeps a command sequence of the plugin as one', () => {
    const macroSteps = [
      { type: 'command' as const, command: 'Home', stopOnError: true },
      { type: 'delay' as const, delay: 500 },
    ];
    const device = buildDeviceFromTemplate(template, ['plugin'], {}, '', {
      ...plugin,
      default_commands: [{ name: 'Home' }, { name: 'Wake', transport: 'macro', macroSteps }],
    });
    const wake = device.commands?.find((command) => command.name === 'Wake');
    expect(wake).toMatchObject({ transport: 'macro', macroSteps });
    expect(wake?.keyCode).toBeUndefined();
  });

  it('gives a Bluetooth transport the host identity its settings name', () => {
    const bt = {
      ...template,
      transports: {
        bt: {
          default: true,
          label: 'Bluetooth (Hisense identity)',
          settings: { vendor_id: '0x000D', product_id: '0x3838', name: 'Hisense' },
        },
        ir: {},
      },
      commands: [],
    };
    expect(buildDeviceFromTemplate(bt, ['bt'], {}, 'Projector')).toMatchObject({
      transports: ['bt'],
      btVendorId: 0x000d,
      btProductId: 0x3838,
      btName: 'Hisense',
    });
    expect(buildDeviceFromTemplate(bt, ['ir'], {}, 'Projector')).not.toHaveProperty('btVendorId');
    const unusable = {
      ...bt,
      transports: {
        bt: { default: true, settings: { vendor_id: '0x10000', product_id: 'x', name: ' ' } },
      },
    };
    expect(buildDeviceFromTemplate(unusable, ['bt'], {}, 'Projector')).not.toMatchObject({
      btVendorId: expect.anything(),
      btProductId: expect.anything(),
      btName: expect.anything(),
    });
    const withField = {
      ...bt,
      setup: { fields: [{ key: 'tv_name', label: 'Name', type: 'string' }] },
      transports: { bt: { default: true, settings: { name: '{{tv_name}}', vendor_id: 13 } } },
    };
    expect(
      buildDeviceFromTemplate(
        withField,
        ['bt'],
        setupValues(withField, { tv_name: 'Living room' }),
        'Projector',
      ),
    ).toMatchObject({ btVendorId: 13, btName: 'Living room' });
  });

  it('gives an MQTT transport a topic level made from the name', () => {
    const mqtt = { ...template, transports: { mqtt: { default: true } }, commands: [] };
    expect(buildDeviceFromTemplate(mqtt, ['mqtt'], {}, 'Den / AVR').mqttTopic).toBe(
      '{base_topic}/button/den_avr/{command}',
    );
  });

  it('lists the transports with their labels, defaults and plugin', () => {
    expect(templateTransports(template)).toEqual([
      { key: 'tcp', label: 'Telnet', default: true, plugin: '' },
      { key: 'http', label: 'HTTP', default: false, plugin: '' },
      { key: 'plugin', label: '', default: false, plugin: 'demo-plug' },
      { key: 'ir', label: 'IR', default: false, plugin: '' },
    ]);
  });
});
