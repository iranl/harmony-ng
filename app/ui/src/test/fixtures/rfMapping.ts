import type { RemoteSlotMap } from '../../lib/services/types';

/**
 * `GET /api/rf-mapping?slot=1` (docs/API.md 7.6) for a touch remote: an activity's keys with its
 * on-screen buttons and favourites, a device page's keys with its own buttons, and a key layer.
 * Screen buttons and favourites carry how the remote draws them (`icon`, `width`, `iconOnly`).
 */
export const rfMappingFixture = {
  activities: {
    '-1': { VolumeUp: { action: 'device_cmd', deviceId: '2', command: 'VolumeUp' } },
    '100': {
      Red: { action: 'layer_toggle', layer: 'kodi' },
      screen_buttons: [
        { label: 'Mute', deviceId: '2', command: 'Mute', icon: 'mute.png', width: 'half' },
        { label: 'Sleep', action: 'sleep_timer', icon: 'footermenu_sleeptimer.png' },
      ],
      favoritesEnabled: true,
      favorites: [{ label: 'BBC One', deviceId: '1', command: 'Number1', icon: 'bbc.png' }],
    },
  },
  devices: {
    '1': {
      Select: { deviceId: '1', command: 'Ok' },
      screen_buttons: [{ label: 'Guide', command: 'Guide', icon: 'guide.png', iconOnly: true }],
    },
  },
  layers: { kodi: { Select: { deviceId: '3', command: 'Select' } } },
} satisfies RemoteSlotMap;
