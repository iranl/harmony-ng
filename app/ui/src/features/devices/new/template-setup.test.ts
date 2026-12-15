import { describe, expect, it } from 'vitest';
import type { DeviceTemplate } from '../../../lib/services/device-templates';
import { hasSetupErrors, openSetup, setupErrors, setupName } from './template-setup';

const template: DeviceTemplate = {
  schema: 1,
  name: 'Kodi',
  transports: { http: { default: true }, bt: { label: 'Bluetooth keyboard' } },
  setup: {
    fields: [
      { key: 'host', type: 'string', required: true },
      { key: 'port', type: 'number', default: 8080, required: true },
    ],
  },
  commands: [],
};

describe('template setup', () => {
  it('opens with a unique name, the default transports and the field defaults', () => {
    expect(openSetup(template, ['kodi'])).toEqual({
      name: 'Kodi 2',
      defaultName: 'Kodi 2',
      transports: ['http'],
      typed: { host: '', port: '8080' },
    });
  });

  it('reports no transport, a required field left empty and a number out of range', () => {
    const errors = setupErrors(template, {
      name: 'Kodi',
      defaultName: 'Kodi',
      transports: [],
      typed: { host: ' ', port: '99999' },
    });

    expect(errors).toEqual({
      transports: 'device_new.transports_required',
      fields: { host: 'device_new.field_required', port: 'device_new.field_invalid' },
    });
    expect(hasSetupErrors(errors)).toBe(true);
    expect(
      hasSetupErrors(setupErrors(template, { ...openSetup(template, []), typed: { host: 'h' } })),
    ).toBe(false);
  });

  it('refuse a name the Hub would cut', () => {
    const errors = setupErrors(template, { ...openSetup(template, []), name: 'é'.repeat(128) });

    expect(errors).toEqual({
      name: 'device_new.name_too_long',
      fields: { host: 'device_new.field_required' },
    });
    expect(hasSetupErrors({ ...errors, fields: {} })).toBe(true);
  });

  it('sends the name typed without its outer spaces, else the default, and checks that one', () => {
    const long = openSetup({ ...template, name: 'x'.repeat(256) }, []);
    expect(setupName({ ...long, name: ' ' })).toBe('x'.repeat(256));
    expect(setupErrors(template, { ...long, name: '' }).name).toBe('device_new.name_too_long');
    expect(setupErrors(template, { ...long, name: ` ${'a'.repeat(255)} ` }).name).toBeUndefined();
  });
});
