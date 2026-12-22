import type { RfRemoteConfig } from '../../lib/services/types';

/**
 * `GET /api/rf/remote-config?slot=1` (docs/API.md 7.4) as a Hub answers it after a client saved
 * settings: camelCase names, with the snake_case names of the settings that client wrote.
 */
export const remoteConfigFixture: RfRemoteConfig = {
  slot: 1,
  brightness: 3,
  timeout: 15,
  touchEnabled: true,
  navToggleKey: 0,
  navToggleMode: 0,
  usbEth: false,
  confirmActivity: true,
  version: 34,
  touchSensitivity: 2,
  remoteMode: 0,
  gyroEnabled: true,
  btnBacklight: 1,
  nightStart: 16,
  nightEnd: 12,
  capButtonsEnabled: true,
  language: 'fr',
  theme: 'colourful',
  layout: 'grid',
  physicalNavEnabled: false,
  physical_nav: 0,
  fontSize: 'normal',
  font_size: 0,
  numpadEnabled: true,
  noScreen: false,
  no_screen: 0,
  powerDebug: false,
  power_debug: 0,
  debugLogging: false,
  debug_logging: 0,
  keyAckEnabled: true,
  longPressMs: 600,
  doublePressMs: 300,
};
