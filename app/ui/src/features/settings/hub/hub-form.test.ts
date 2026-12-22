import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { formChanges, formErrors, hubForm, ledMode, normalizeSource } from './hub-form';
import { detectTimeZone, HUB_TIME_ZONES, timeZoneLabel } from './timezones';

const saved = { ...hubSettingsFixture, update_repo_default: 'https://example.com/ota4' };

describe('hub form', () => {
  it('shows the front light values the Hub still accepts as it shows them', () => {
    expect(ledMode('amber')).toBe('amber');
    expect(ledMode('orange')).toBe('amber');
    expect(ledMode('always_off')).toBe('off');
    expect(ledMode('flashing_fast')).toBe('green');
    expect(ledMode('purple')).toBe('green');
  });

  it('stores a source without its trailing parts, and the default as empty', () => {
    expect(
      normalizeSource(' https://mirror.example/ota/bin/mips/ ', saved.update_repo_default),
    ).toBe('https://mirror.example/ota');
    expect(normalizeSource('https://example.com/ota4/', saved.update_repo_default)).toBe('');
  });

  it('takes the source of the v3 releases and former org URLs for the official one, as the Hub does', () => {
    expect(
      normalizeSource(
        'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota/',
        saved.update_repo_default,
      ),
    ).toBe('');
    expect(
      normalizeSource(
        'https://raw.githubusercontent.com/iranl/harmony-ng/ota/',
        saved.update_repo_default,
      ),
    ).toBe('');
    expect(
      normalizeSource(
        'https://raw.githubusercontent.com/iranl/harmony-ng/ota4/',
        'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4',
      ),
    ).toBe('');
  });

  it('opens unchanged on a Hub that stores the default source by its address', () => {
    const stored = { ...saved, update_repo: saved.update_repo_default };
    expect(hubForm(stored).update_repo).toBe('');
    expect(formChanges(hubForm(stored), stored)).toEqual({});
  });

  it('reads the daily update check as on when the Hub does not report it', () => {
    expect(hubForm(saved).auto_update_check).toBe(true);
    const off = { ...saved, auto_update_check: false };
    expect(hubForm(off).auto_update_check).toBe(false);
    expect(formChanges({ ...hubForm(off), auto_update_check: true }, off)).toEqual({
      auto_update_check: true,
    });
  });

  it('sends only the fields that changed, trimmed as the Hub stores them', () => {
    const form = hubForm(saved);
    expect(formChanges(form, saved)).toEqual({});
    expect(
      formChanges(
        {
          ...form,
          hub_name: '  Living room  ',
          ntp_server: ' time.example ',
          led_mode: 'off',
          led_ack: true,
          update_repo: 'https://example.com/ota4',
        },
        saved,
      ),
    ).toEqual({
      hub_name: 'Living room',
      ntp_server: 'time.example',
      led_mode: 'off',
      led_ack: true,
    });
  });

  it('keeps a stored legacy front light value unchanged until it is picked', () => {
    expect(formChanges(hubForm({ ...saved, led_mode: 'always_on' }), saved)).toEqual({});
  });

  it('refuses what the Hub would refuse or cut: long names in bytes, NTP, source', () => {
    const form = hubForm(saved);
    expect(formErrors(form)).toEqual({});
    expect(formErrors({ ...form, hub_name: '   ' }).hub_name).toBe('hub_page.name_empty');
    expect(formErrors({ ...form, hub_name: 'a'.repeat(63) }).hub_name).toBeUndefined();
    expect(formErrors({ ...form, hub_name: 'a'.repeat(64) }).hub_name).toBe('hub_page.name_long');
    // 32 two-byte letters are 64 bytes: over the Hub's 63.
    expect(formErrors({ ...form, hub_name: 'é'.repeat(32) }).hub_name).toBe('hub_page.name_long');

    for (const ntp of ['', 'pool.ntp.org', '192.168.1.1', '[2001:db8::1]', 'fe80::1']) {
      expect(formErrors({ ...form, ntp_server: ntp }).ntp_server, ntp).toBeUndefined();
    }
    for (const ntp of ['time server', 'ntp.example/x', 'a'.repeat(128)]) {
      expect(formErrors({ ...form, ntp_server: ntp }).ntp_server, ntp).toBe('hub_page.ntp_invalid');
    }

    expect(formErrors({ ...form, update_repo: 'https://mirror.example/ota' })).toEqual({});
    for (const source of ['ftp://mirror.example', 'https://mirror.example/a b', 'https://"x"']) {
      expect(formErrors({ ...form, update_repo: source }).update_repo, source).toBe(
        'hub_page.source_invalid',
      );
    }
  });
});

describe('time zones', () => {
  it('lists the names the Hub knows (payload/source/timezone_db.c), UTC first', () => {
    // Vitest runs in app/ui.
    const source = readFileSync(resolve('../../payload/source/timezone_db.c'), 'utf8');
    const table = source.slice(source.indexOf('s_iana_mappings[]'));
    const known = [...table.slice(0, table.indexOf('};')).matchAll(/\{\s*"([^"]+)"/g)].map(
      (match) => match[1],
    );
    expect(HUB_TIME_ZONES[0]).toBe('UTC');
    for (const zone of HUB_TIME_ZONES) expect(known, zone).toContain(zone);
    const named = known.filter((zone) => zone.includes('/') && !zone.startsWith('Etc/'));
    expect([...HUB_TIME_ZONES.slice(1)].sort()).toEqual(named.sort());
  });

  it('detects this device’s zone under the Hub’s name, or says it is unknown', () => {
    expect(detectTimeZone('Europe/Paris')).toBe('Europe/Paris');
    expect(detectTimeZone('Asia/Calcutta')).toBe('Asia/Kolkata');
    expect(detectTimeZone('Etc/UTC')).toBe('UTC');
    expect(detectTimeZone('America/Boise')).toBeNull();
    expect(detectTimeZone('')).toBeNull();
  });

  it('shows a zone with spaces', () => {
    expect(timeZoneLabel('America/Los_Angeles')).toBe('America/Los Angeles');
  });
});
