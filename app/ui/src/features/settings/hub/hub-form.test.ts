import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { formChanges, formErrors, hubForm, ledMode, nightTimes } from './hub-form';
import { detectTimeZone, HUB_TIME_ZONES, timeZoneLabel } from './timezones';

const saved = hubSettingsFixture;

describe('hub form', () => {
  it('shows the front light values the Hub still accepts as it shows them', () => {
    expect(ledMode('amber')).toBe('amber');
    expect(ledMode('orange')).toBe('amber');
    expect(ledMode('always_off')).toBe('off');
    expect(ledMode('flashing_fast')).toBe('green');
    expect(ledMode('purple')).toBe('green');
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

  it('reads the night window, with the Hub defaults when an older Hub has none', () => {
    const form = hubForm(saved);
    expect([form.led_night_enabled, form.led_night_start, form.led_night_end]).toEqual([
      false,
      '22:00',
      '07:00',
    ]);
    const night = {
      ...saved,
      led_night_enabled: true,
      led_night_start: '23:15',
      led_night_end: '06:30',
    };
    expect(formChanges(hubForm(night), night)).toEqual({});
    expect(formChanges({ ...hubForm(night), led_night_end: '07:00' }, night)).toEqual({
      led_night_end: '07:00',
    });
  });

  it('offers the night times every half hour, and a time stored otherwise', () => {
    const times = nightTimes('22:00');
    expect(times).toHaveLength(48);
    expect([times[0], times[1], times[47]]).toEqual(['00:00', '00:30', '23:30']);
    const odd = nightTimes('23:15');
    expect(odd).toHaveLength(49);
    expect(odd.indexOf('23:15')).toBe(odd.indexOf('23:00') + 1);
    expect(nightTimes('25:00')).toHaveLength(48);
  });

  it('refuses a night window that starts and ends at the same time', () => {
    const form = { ...hubForm(saved), led_night_start: '06:00', led_night_end: '06:00' };
    expect(formErrors(form).led_night_end).toBeUndefined();
    expect(formErrors({ ...form, led_night_enabled: true }).led_night_end).toBe(
      'hub_page.led_night_same',
    );
  });

  it('keeps a stored legacy front light value unchanged until it is picked', () => {
    expect(formChanges(hubForm({ ...saved, led_mode: 'always_on' }), saved)).toEqual({});
  });

  it('refuses what the Hub would refuse or cut: long names in bytes, NTP', () => {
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
