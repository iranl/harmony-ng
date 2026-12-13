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
    });
    expect(readRemoteSettings({})).toEqual(DEFAULT_REMOTE_SETTINGS);
  });

  it('shows a list layout while the physical buttons navigate', () => {
    expect(readRemoteSettings({ physical_nav: 1, layout: 'grid' }).layout).toBe('list');
  });

  it('sends the stored file back with the changed settings under every name', () => {
    const stored = readRemoteSettings(remoteConfigFixture);
    const edited = { ...stored, language: 'de' as const, touchEnabled: false, debugLogging: true };
    expect(changedSettings(stored, edited)).toEqual(['language', 'touchEnabled', 'debugLogging']);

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
