import { describe, expect, it } from 'vitest';
import type { InstalledPlugin } from '../../lib/services/types';
import { runningPlugin } from '../../test/fixtures/plugins';
import { configFields, configValues, defaultConfig, typedConfig } from './plugin-config';

/** A plugin with settings of each kind, one without a key. */
const plugin: InstalledPlugin = {
  ...runningPlugin,
  device_definition: {
    device_type: 'demotv',
    config_fields: [
      { key: 'host', label: 'Host', type: 'string' },
      { key: 'port', label: 'Port', type: 'Number', default: 8002 },
      { key: 'use_ir', label: 'Use IR', type: 'Boolean', default: 'true' },
      { key: 'legacy', type: 'boolean', default: 0 },
      { key: 'token', label: 'Token', type: 'Password' },
      { key: '', label: 'Broken' },
    ],
  },
};

describe('plugin settings', () => {
  it('leave out a field without a key', () => {
    expect(configFields(plugin).map((field) => field.key)).toEqual([
      'host',
      'port',
      'use_ir',
      'legacy',
      'token',
    ]);
    expect(configFields(undefined)).toEqual([]);
  });

  it('open at their defaults, a switch read as the Hub reads it', () => {
    expect(defaultConfig(plugin)).toEqual({
      host: '',
      port: '8002',
      use_ir: true,
      legacy: false,
      token: '',
    });
  });

  it('are saved typed, an empty one taking its default, a password with its spaces', () => {
    expect(
      configValues(plugin, { host: ' 10.0.0.9 ', port: '', use_ir: false, token: ' s3cret ' }),
    ).toEqual({
      host: '10.0.0.9',
      port: 8002,
      use_ir: false,
      legacy: false,
      token: ' s3cret ',
    });
    expect(configValues(plugin, { port: '55000' })).toMatchObject({ port: 55000, use_ir: true });
  });

  it("show a device's stored settings, a switch read as the Hub reads it", () => {
    expect(
      typedConfig(plugin, { host: '10.0.0.9', port: 55000, use_ir: 0, token: ' kept ', pin: 1 }),
    ).toEqual({
      host: '10.0.0.9',
      port: '55000',
      use_ir: false,
      legacy: false,
      token: ' kept ',
    });
  });
});
