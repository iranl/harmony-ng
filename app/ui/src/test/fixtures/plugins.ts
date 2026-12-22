import type { InstalledPlugin, MarketplacePlugin, PluginList } from '../../lib/services/types';

/** `GET /api/plugins` (payload/source/plugin_mgr.c): one plugin of each state. Placeholder data. */
export const runningPlugin = {
  id: 'demo-tv',
  name: 'Demo TV',
  version: '1.2.0',
  description: 'Controls a demo TV over the network.',
  enabled: true,
  running: true,
  stopped: false,
  restarts: 0,
  compatible: true,
  pid: 4242,
  device_definition: {
    device_type: 'demotv',
    display_name: 'Demo TV',
    config_fields: [{ key: 'host', label: 'Hostname / IP Address', type: 'string' }],
  },
  manifest: {
    pairing: { supported: true, type: 'pin_display', pin_length: 4, button_label: 'Pair with TV' },
  },
  size_formatted: '48.0 KB',
} satisfies InstalledPlugin;

export const stoppedPlugin = {
  id: 'demo-wol',
  name: 'Demo Wake',
  version: '0.9.0',
  enabled: true,
  running: false,
  stopped: true,
  restarts: 0,
  compatible: true,
  size_formatted: '12.0 KB',
} satisfies InstalledPlugin;

export const disabledPlugin = {
  id: 'demo-old',
  name: 'Demo Old',
  version: '1.0.0',
  enabled: false,
  running: false,
  stopped: true,
  restarts: 0,
  compatible: false,
  incompatible_reason: 'built for v4',
  size_formatted: '20.0 KB',
} satisfies InstalledPlugin;

/**
 * A plugin with a catalogue (docs/PLUGINS.md, `default_commands`, `optional_commands`, the
 * infrared alternative and a range). Placeholder data.
 */
export const cataloguePlugin = {
  ...runningPlugin,
  id: 'samsung-tv',
  name: 'Samsung TV',
  device_definition: {
    device_type: 'samsungtv',
    config_fields: [
      { key: 'hdmi_via_ir', label: 'Send the HDMI keys as infrared', type: 'boolean' },
    ],
    default_commands: [
      { name: 'Home', keyCode: 'PLUGIN:samsung-tv:KEY_HOME' },
      {
        name: 'HDMI 2',
        keyCode: 'PLUGIN:samsung-tv:KEY_HDMI2',
        irKeyCode: 'G:GoVideoO1 32 Bit:()(0xE0E07D82)():3',
        irWhen: 'hdmi_via_ir',
      },
    ],
    optional_commands: [
      { name: 'Volume', keyCode: 'PLUGIN:samsung-tv:SET_VOLUME', range: [0, 100] },
      { name: 'home', keyCode: 'PLUGIN:samsung-tv:KEY_HOME2' },
    ],
  },
} satisfies InstalledPlugin;

export const pluginsFixture = {
  ok: true,
  plugins: [runningPlugin, stoppedPlugin, disabledPlugin],
  storage: {
    total_bytes: 10_000_000,
    free_bytes: 4_000_000,
    used_bytes: 6_000_000,
    total_formatted: '9.5 MB',
    free_formatted: '3.8 MB',
    used_formatted: '5.7 MB',
  },
} satisfies PluginList;

const repository = 'https://example.com/plugins/repository.json';

/** `GET /api/plugins/marketplace`: an update, a new plugin, a too new one and one up to date. */
export const marketplaceFixture = [
  {
    id: 'demo-tv',
    name: 'Demo TV',
    author: 'Example',
    version: '1.3.0',
    repository,
    homepage: 'https://example.com/plugins/demo-tv',
    download_url: 'https://example.com/plugins/demo-tv-1.3.0.tar.gz',
    sha256: 'a'.repeat(64),
    compatible: true,
  },
  {
    id: 'demo-receiver',
    name: 'Demo Receiver',
    author: 'Example',
    description: 'Controls a demo receiver.',
    version: '2.0.0',
    repository,
    homepage: 'https://example.com/plugins/demo-receiver',
    download_url: 'https://example.com/plugins/demo-receiver-2.0.0.tar.gz',
    sha256: 'b'.repeat(64),
    device_definition: { device_type: 'receiver', display_name: 'Demo Receiver' },
    compatible: true,
  },
  {
    id: 'demo-future',
    name: 'Demo Future',
    version: '1.0.0',
    repository,
    download_url: 'https://example.com/plugins/demo-future-1.0.0.tar.gz',
    sha256: 'c'.repeat(64),
    min_harmony_version: '9.0.0',
    compatible: false,
    incompatible_reason: 'needs Harmony-NG 9.0.0',
  },
  {
    id: 'demo-wol',
    name: 'Demo Wake',
    version: '0.9.0',
    repository,
    download_url: 'https://example.com/plugins/demo-wol-0.9.0.tar.gz',
    sha256: 'd'.repeat(64),
    compatible: true,
  },
] satisfies MarketplacePlugin[];
