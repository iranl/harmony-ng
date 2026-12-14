import type { DeviceStateEntry, DeviceStateEvent } from '../../lib/services/types';

/** docs/API.md 13.5: a device reported by Home Assistant, on, with its display fields. */
export const deviceStateOnFixture = {
  device: '2001',
  source: 'ha',
  available: true,
  power: 'on',
  input: 'HDMI 1',
  volume: 0.35,
  muted: false,
  playing: 'playing',
  app: 'Example App',
  level: null,
  since: 1762387000,
  age: 4,
} satisfies DeviceStateEntry;

/** docs/API.md 13.2: a Bluetooth link the Hub has not tried yet, so nothing is known. */
export const deviceStateUnknownFixture = {
  device: '2002',
  source: 'bt_link',
  available: false,
  power: 'unknown',
  input: null,
  since: null,
  age: null,
} satisfies DeviceStateEntry;

/** docs/API.md 10.13f: the TV went off and the media player left the list. */
export const deviceStateEventFixture = {
  type: 'device_state',
  seq: 47,
  ts: 1762387300,
  devices: [
    { ...deviceStateOnFixture, power: 'off', input: null, since: 1762387300, age: 0 },
    { device: '2002', removed: true },
  ],
} satisfies DeviceStateEvent;
