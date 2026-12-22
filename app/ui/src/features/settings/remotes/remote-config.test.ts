import { describe, expect, it } from 'vitest';
import { remoteConfigFixture } from '../../../test/fixtures/rfRemoteConfig';
import {
  changedSettings,
  DEFAULT_REMOTE_SETTINGS,
  navKeysActive,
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
      gyroEnabled: true,
      debugLogging: false,
      keyAckEnabled: true,
      longPressMs: 600,
      doublePressMs: 300,
    });
  });

  it('leaves the old Physical Button Nav switch and navKeysActive out of the body', () => {
    const stored = {
      ...remoteConfigFixture,
      physicalNavEnabled: true,
      physical_nav: 1,
      navKeysActive: true,
    };
    const body = remoteConfigBody(stored, readRemoteSettings(stored), 1);
    expect(body).not.toHaveProperty('physicalNavEnabled');
    expect(body).not.toHaveProperty('physical_nav');
    expect(body).not.toHaveProperty('navKeysActive');
    expect(navKeysActive(stored)).toBe(true);
    expect(navKeysActive(remoteConfigFixture)).toBe(false);
  });

  it.each(['aurora', 'dusk', 'tide'])('keeps %s when editing another setting', (theme) => {
    const stored = { ...remoteConfigFixture, theme };
    const edited = { ...readRemoteSettings(stored), brightness: 4 };
    expect(edited.theme).toBe(theme);
    expect(remoteConfigBody(stored, edited, 1)).toMatchObject({ theme, brightness: 4 });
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

  it('preserves handset themes on unrelated edits and allows an explicit Classic choice', () => {
    for (const config of [{}, { theme: 'original' }]) {
      const edited = { ...readRemoteSettings(config), brightness: 4 };
      expect(remoteConfigBody(config, edited, 1)).not.toHaveProperty('theme');
      const classic = { ...edited, theme: 'classic' as const };
      expect(changedSettings(edited, classic)).toEqual(['theme']);
      expect(remoteConfigBody(config, classic, 1).theme).toBe('classic');
    }
  });

  it('sends the stored file back with every setting under every name', () => {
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

    expect(remoteConfigBody(remoteConfigFixture, edited, 1)).toEqual({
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
      // The settings left as they were, under the names the file did not have.
      confirm_act: 1,
      btn_backlight: 1,
      night_start: 16,
      night_end: 12,
      cap_buttons: 1,
      touch_sensitivity: 2,
      gyro: 1,
    });
  });

  it('writes a setting the file left out as the page shows it, not as the Hub defaults it', () => {
    // A POST without touchEnabled or confirmActivity turns them off (docs/API.md 7.4).
    const older = Object.fromEntries(
      Object.entries(remoteConfigFixture).filter(
        ([key]) => !/^(touchEnabled|confirmActivity)$/.test(key),
      ),
    );
    const shown = readRemoteSettings(older);
    expect(remoteConfigBody(older, shown, 2)).toMatchObject({
      slot: 2,
      touchEnabled: true,
      touch: 1,
      confirmActivity: true,
      confirm_act: 1,
    });
  });
});
