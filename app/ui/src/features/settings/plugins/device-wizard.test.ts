import { describe, expect, it } from 'vitest';
import { routes, type AppRoute } from '../../../lib/router/routes';
import { addDeviceHref, DEVICE_WIZARD_ROUTE } from './device-wizard';

describe('addDeviceHref', () => {
  it('gives no address while the app has no device wizard', () => {
    // /devices/new is a device id until the wizard's route comes before /devices/:id.
    expect(addDeviceHref('demo-tv')).toBeNull();
  });

  it('opens the wizard on the plugin once its route exists', () => {
    const wizard: AppRoute = {
      name: DEVICE_WIZARD_ROUTE,
      pattern: '/devices/new',
      titleKey: 'nav.devices',
      load: () => Promise.reject(new Error('not loaded in this test')),
    };
    expect(addDeviceHref('demo tv', [wizard, ...routes])).toBe('#/devices/new?plugin=demo%20tv');
  });
});
