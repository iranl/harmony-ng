import { describe, expect, it } from 'vitest';
import { bundleFixture, safeBundleFixture } from '../../test/fixtures/backup';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  backupFileText,
  backupTargets,
  checkBackup,
  compareRestored,
  exportBackup,
  importBackup,
  targetOfFile,
} from './backup';

type Get = (path: string) => Promise<unknown>;
type Post = (path: string, body: Record<string, unknown>) => Promise<unknown>;

const devicesFile = JSON.stringify(bundleFixture().devices);

describe('backup requests', () => {
  it('exports and imports through docs/API.md 9.1 and 9.2', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => ({ ok: true }),
    );
    await exportBackup(http, 'network');
    await exportBackup(http, 'bundle', true);
    await importBackup(http, 'bundle', bundleFixture(), false);
    expect(http.get.mock.calls[0]?.[0]).toBe('/export/network');
    expect(http.get.mock.calls[1]?.[0]).toBe('/export/bundle?secrets=1');
    expect(http.post.mock.calls[0]?.slice(0, 2)).toEqual([
      '/import',
      { target: 'bundle', payload: bundleFixture(), restore_network: false },
    ]);
  });

  it('offers no Hub id target, which the Hub does not have', () => {
    expect(backupTargets.map((target) => target.id)).not.toContain('hub_id');
    expect(backupTargets.map((target) => target.id)).not.toContain('remotes');
  });

  it('writes a JSON backup back as JSON and a text file as it came', () => {
    expect(JSON.parse(backupFileText({ a: 1 }))).toEqual({ a: 1 });
    expect(backupFileText('ssid=x\n')).toBe('ssid=x\n');
  });
});

describe('targetOfFile', () => {
  it('knows the files the Hub names, also when the browser numbered a second copy', () => {
    expect(targetOfFile('wpa_supplicant.conf', '')).toBe('wifi');
    expect(targetOfFile('C:\\backups\\devices (1).json', '')).toBe('devices');
    expect(targetOfFile('ethernet.conf', '')).toBe('network');
  });

  it('recognises a renamed full backup by its sections', () => {
    expect(targetOfFile('saturday.json', JSON.stringify(bundleFixture()))).toBe('bundle');
    expect(targetOfFile('saturday.json', devicesFile)).toBeNull();
  });
});

describe('checkBackup', () => {
  it('lists the sections of a full backup with the device and activity counts', () => {
    const check = checkBackup('bundle', JSON.stringify(bundleFixture()));
    expect(check.ok).toBe(true);
    if (!check.ok) return;
    expect(check.sections).toContainEqual({ key: 'devices', count: 2 });
    expect(check.sections).toContainEqual({ key: 'activities', count: 1 });
    expect(check.sections.map((section) => section.key)).toContain('hub_id');
    expect(check.sections.map((section) => section.key)).not.toContain('version');
  });

  it('takes the Home Assistant icons as an object, as the Hub does', () => {
    const icons = (value: unknown) =>
      checkBackup('bundle', JSON.stringify({ ...bundleFixture(), ha_icons: value }));
    const good = icons({ ha_light: 'bulb_on.png' });
    expect(good.ok && good.sections.map(({ key }) => key)).toContain('ha_icons');
    expect(icons('ha_light=bulb_on.png').ok).toBe(false);
    expect(icons(['bulb_on.png']).ok).toBe(false);
  });

  it('knows what a file was downloaded without, and that an older one holds everything', () => {
    const leftOut = (target: 'bundle' | 'mqtt', value: unknown) => {
      const check = checkBackup(target, JSON.stringify(value));
      return check.ok ? check.leftOut : undefined;
    };
    expect(leftOut('bundle', safeBundleFixture())).toEqual(safeBundleFixture().secrets_left_out);
    expect(leftOut('bundle', bundleFixture())).toBeNull();
    expect(leftOut('bundle', { ...bundleFixture(), secrets_left_out: ['x', {}, null] })).toEqual(
      [],
    );
    const password = { section: 'mqtt', field: 'password' };
    expect(leftOut('mqtt', { host: 'broker.example.com', secrets_left_out: [password] })).toEqual([
      password,
    ]);
  });

  it('refuses what the Hub would refuse, naming the section', () => {
    const bad = (change: Record<string, unknown>) =>
      checkBackup('bundle', JSON.stringify({ ...bundleFixture(), ...change }));
    expect(bad({ rf_slot_map: '1 1 2 3 4 5' })).toEqual({
      ok: false,
      problem: { reason: 'invalid', section: 'rf_slot_map' },
    });
    expect(bad({ settings: [] })).toMatchObject({ problem: { section: 'settings' } });
    expect(bad({ btstack_keys: 'not base64!' })).toMatchObject({
      problem: { section: 'btstack_keys' },
    });
    expect(bad({ activities: { list: [] } })).toMatchObject({ problem: { section: 'activities' } });
  });

  it('takes what the Hub skips: an empty list and an old numeric Hub id', () => {
    const check = checkBackup(
      'bundle',
      JSON.stringify({ ...bundleFixture(), activities: [], hub_id: 2017 }),
    );
    expect(check).toMatchObject({ ok: true });
  });

  it('stops a file of the wrong type', () => {
    expect(checkBackup('bundle', devicesFile)).toEqual({
      ok: false,
      problem: { reason: 'not_bundle' },
    });
    expect(checkBackup('devices', JSON.stringify(bundleFixture()))).toEqual({
      ok: false,
      problem: { reason: 'bundle_for_section' },
    });
    expect(checkBackup('wifi', devicesFile)).toEqual({
      ok: false,
      problem: { reason: 'json_for_text' },
    });
    expect(checkBackup('activities', devicesFile)).toEqual({
      ok: false,
      problem: { reason: 'invalid', section: 'activities' },
    });
    expect(checkBackup('mqtt', '{"host":')).toEqual({ ok: false, problem: { reason: 'not_json' } });
    expect(checkBackup('auth', '  \n')).toEqual({ ok: false, problem: { reason: 'empty' } });
  });

  it('stops a list that would remove every device', () => {
    expect(checkBackup('devices', '{"devices":[]}')).toEqual({
      ok: false,
      problem: { reason: 'no_items' },
    });
  });

  it('sends JSON parsed and text as it is', () => {
    expect(checkBackup('devices', devicesFile)).toEqual({
      ok: true,
      payload: bundleFixture().devices,
      sections: [{ key: 'devices', count: 2 }],
      leftOut: null,
    });
    expect(checkBackup('wifi', 'network={}\n')).toMatchObject({
      ok: true,
      payload: 'network={}\n',
    });
  });
});

describe('compareRestored', () => {
  it('does not take the list of what was left out for a setting of the Hub', () => {
    const sent = { host: 'broker.example.com', secrets_left_out: [{ section: 'mqtt' }] };
    const stored = { host: 'broker.example.com', password: 'placeholder' };
    expect(compareRestored('mqtt', sent, stored, false).matching).toEqual(['mqtt']);
  });

  it('finds a full backup stored as sent, with the Hub own additions', () => {
    const stored = bundleFixture();
    const devices = stored.devices as { devices: Record<string, unknown>[] };
    // The Hub adds fields to devices and keeps its Home Assistant devices after them.
    devices.devices[0] = { ...devices.devices[0], raw: 'x' };
    devices.devices.push({ id: 'ha.1', name: 'Lamp' });
    stored.mqtt = { ...(stored.mqtt as object), client_id: 'hub' };
    stored.wifi = (stored.wifi as string).replace(/\n/g, '\r\n');

    expect(compareRestored('bundle', bundleFixture(), stored, true)).toEqual({
      matching: [
        'devices',
        'activities',
        'settings',
        'mqtt',
        'wifi',
        'network',
        'bt_remote_map',
        'rf_slot_map',
        'hub_id',
        'btstack_keys',
      ],
      differing: [],
      kept: [],
      unchecked: [],
    });
  });

  it('reports a section the Hub stored otherwise or lost', () => {
    const stored = bundleFixture();
    stored.settings = { hub_name: 'Other' };
    delete stored.hub_id;
    expect(compareRestored('bundle', bundleFixture(), stored, true).differing).toEqual([
      'settings',
      'hub_id',
    ]);
  });

  it('keeps the network sections out without the network option', () => {
    const stored = { ...bundleFixture(), wifi: 'other', network: 'other' };
    const result = compareRestored('bundle', bundleFixture(), stored, false);
    expect(result.kept).toEqual(['wifi', 'network']);
    expect(result.differing).toEqual([]);
  });

  it('does not compare the sections the Hub rewrites', () => {
    const sent = { ...bundleFixture(), auth: 'admin:x', bluetooth: { devices: [] } };
    expect(compareRestored('bundle', sent, bundleFixture(), true).unchecked).toEqual([
      'auth',
      'bluetooth',
    ]);
  });

  it('compares a single file', () => {
    const sent = bundleFixture().devices;
    expect(compareRestored('devices', sent, sent, false).matching).toEqual(['devices']);
    expect(compareRestored('devices', sent, { devices: [] }, false).differing).toEqual(['devices']);
    expect(compareRestored('network', 'iface eth0\n', 'iface eth0', false).matching).toEqual([
      'network',
    ]);
  });
});
