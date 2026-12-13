import { describe, expect, it } from 'vitest';
import { remoteConfigFixture } from '../../../test/fixtures/rfRemoteConfig';
import {
  changedSettings,
  DEFAULT_REMOTE_SETTINGS,
  readRemoteSettings,
  remoteConfigBody,
} from './remote-config';

describe('remote-config', () => {
  it('reads the settings a Hub stored under their camelCase names', () => {
    expect(readRemoteSettings(remoteConfigFixture)).toEqual({
      language: 'fr',
      confirmActivity: true,
      numpadEnabled: true,
      noScreen: false,
      brightness: 3,
      timeout: 15,
      btnBacklight: 1,
      nightStart: 16,
      nightEnd: 12,
      theme: 'colourful',
      layout: 'grid',
      fontSize: 'normal',
      touchEnabled: true,
      capButtonsEnabled: true,
      touchSensitivity: 2,
      physicalNavEnabled: false,
      gyroEnabled: true,
      debugLogging: false,
      keyAckEnabled: true,
      longPressMs: 600,
      doublePressMs: 300,
    });
  });

  it('reads the snake_case and older names, and defaults for what is missing or invalid', () => {
    const settings = readRemoteSettings({
      language_id: 3,
      touch: 0,
      gyro: 0,
      btn_backlight: 0,
      night_start: 21,
      font_size: 2,
      powerDebug: true,
      brightness: 9,
      theme: 'neon',
      key_ack_enabled: 1,
      longPressMs: 5000,
    });
    expect(settings).toMatchObject({
      language: 'nl',
      touchEnabled: false,
      gyroEnabled: false,
      btnBacklight: 0,
      nightStart: 21,
      fontSize: 'xlarge',
      debugLogging: true,
      brightness: DEFAULT_REMOTE_SETTINGS.brightness,
      theme: DEFAULT_REMOTE_SETTINGS.theme,
      keyAckEnabled: true,
      // Out of the Hub's 200 to 2000 ms.
      longPressMs: DEFAULT_REMOTE_SETTINGS.longPressMs,
    });
    expect(readRemoteSettings({})).toEqual(DEFAULT_REMOTE_SETTINGS);
  });

  it('sends the stored file back with the changed settings under every name', () => {
    const stored = readRemoteSettings(remoteConfigFixture);
    const edited = {
      ...stored,
      language: 'de' as const,
      touchEnabled: false,
      debugLogging: true,
      keyAckEnabled: false,
      doublePressMs: 250,
    };
    expect(changedSettings(stored, edited)).toEqual([
      'language',
      'touchEnabled',
      'debugLogging',
      'keyAckEnabled',
      'doublePressMs',
    ]);

    const body = remoteConfigBody(remoteConfigFixture, stored, edited, 1);
    expect(body).toEqual({
      ...remoteConfigFixture,
      slot: 1,
      language: 'de',
      language_id: 1,
      touchEnabled: false,
      touch: 0,
      debugLogging: true,
      debug_logging: 1,
      powerDebug: true,
      power_debug: 1,
      keyAckEnabled: false,
      key_ack_enabled: 0,
      doublePressMs: 250,
    });
  });

  it('changes nothing it was not asked to', () => {
    const stored = readRemoteSettings(remoteConfigFixture);
    expect(remoteConfigBody(remoteConfigFixture, stored, { ...stored }, 2)).toEqual({
      ...remoteConfigFixture,
      slot: 2,
    });
  });
});
