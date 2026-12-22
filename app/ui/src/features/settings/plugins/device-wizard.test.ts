import { describe, expect, it } from 'vitest';
import { resolvePath } from '../../../lib/router/routes';
import { addDeviceHref } from './device-wizard';

describe('addDeviceHref', () => {
  it("opens the device wizard on the plugin's type", () => {
    const href = addDeviceHref('demo tv');

    expect(href).toBe('#/devices/new/plugin/demo%20tv');
    const resolution = resolvePath(href);
    expect(resolution.kind === 'route' && resolution.route.name).toBe('device-new-plugin');
    expect(resolution.kind === 'route' && resolution.params).toEqual({ plugin: 'demo tv' });
  });
});
