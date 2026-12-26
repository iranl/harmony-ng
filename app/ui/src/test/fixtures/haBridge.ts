import type { HaBridgeIcons, HaBridgeStatus } from '../../lib/services/ha-bridge';
import type { HaBridgeEvent } from '../../lib/services/types';

/** `ha_bridge`, docs/API.md 12.6: connected instance with one device that left the export. */
export const haBridgeConnectedFixture = {
  type: 'ha_bridge',
  seq: 88,
  ts: 1764770000,
  connected: true,
  instance: '8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f',
  name: 'Home',
  since: 1764769000,
  devices: 12,
  notExported: 1,
} satisfies HaBridgeEvent;

/** Stored instance whose bridge disconnected. */
export const haBridgeLeftFixture = {
  type: 'ha_bridge',
  seq: 89,
  ts: 1764770100,
  connected: false,
  instance: '8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f',
  name: 'Home',
  since: 1764770100,
  devices: 12,
  notExported: 1,
} satisfies HaBridgeEvent;

/** No instance stored (`POST /api/ha-bridge/forget` sends this). */
export const haBridgeEmptyFixture = {
  type: 'ha_bridge',
  seq: 90,
  ts: 1764770200,
  connected: false,
  instance: null,
  name: null,
  since: null,
  devices: 0,
  notExported: 0,
} satisfies HaBridgeEvent;

/** The state carried by the snapshot (docs/API.md 10.14): no `type`, `seq` or `ts`. */
export const haBridgeStateFixture = {
  connected: true,
  instance: '8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f',
  name: 'Home',
  since: 1764769000,
  devices: 12,
  notExported: 1,
} satisfies HaBridgeStatus;

/** `GET /api/ha-bridge/icons` (docs/API.md 12.6): an uploaded icon for the lights. */
export const haBridgeIconsFixture = {
  ok: true,
  icons: { ha_light: 'custom_kodi.png' },
} satisfies HaBridgeIcons;
