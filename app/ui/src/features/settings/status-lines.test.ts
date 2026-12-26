import { flushSync } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import type { HubSnapshot, PluginList, RolledBackUpdate } from '../../lib/services/types';
import { btStatusFixture, btStatusStoppedFixture } from '../../test/fixtures/btStatus';
import { mqttStatusDisabledFixture, mqttStatusFixture } from '../../test/fixtures/mqttStatus';
import { pluginsFixture } from '../../test/fixtures/plugins';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import type { UpdateOffer } from '../../lib/services/update';
import { mockHubHttp } from '../../test/mock-hub-http';
import { SettingsStatus, type StatusHub } from './status-lines.svelte';

/** The Bluetooth status without a Bluetooth remote, for the lines of the Harmony remotes alone. */
const noBle = { ...btStatusFixture, remote: null };

const oneRemote = {
  ...rfStatusFixture,
  slots: rfStatusFixture.slots.map((slot, index) => ({ ...slot, active: index === 0 })),
};

function setup(
  hub: Partial<StatusHub> = {},
  offer: UpdateOffer | null = null,
  plugins?: PluginList,
  memTotalKb: number | null = 59964,
  updates: { count: number; run: null | object; plugins: null | unknown[] } = {
    count: 0,
    run: null,
    plugins: null,
  },
  rolledBack: RolledBackUpdate | null = null,
) {
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/plugins' && plugins) return plugins;
      switch (path) {
        case '/api/status':
          return {
            ...(memTotalKb !== null && { mem_total_kb: memTotalKb }),
            uptime_sec: 2 * 86_400 + 3 * 3_600,
            free_kb: 3072,
            cache_free_kb: 1024,
          };
        case '/api/network-status':
          return { ok: true, mode: 'ethernet', ip: '192.0.2.10' };
        default:
          throw new Error('not here');
      }
    },
    async () => ({}),
  );
  const status = new SettingsStatus(
    {
      connection: 'connected',
      snapshot: snapshotFixture as HubSnapshot,
      rfStatus: oneRemote,
      btStatus: btStatusFixture,
      mqttStatus: mqttStatusFixture,
      ...hub,
    },
    { offer, following: false, rolledBack },
    updates as ConstructorParameters<typeof SettingsStatus>[2],
    http,
    { active: null },
    { preference: 'dark', appThemes: [] },
  );
  return { status, http };
}

describe('SettingsStatus', () => {
  it('sums up each page from the event stream and from what it reads', async () => {
    const { status, http } = setup();
    expect(status.lines.network).toBeUndefined();
    status.load();
    await vi.waitFor(() => expect(status.lines.network).toBe('Ethernet · 192.0.2.10'));
    flushSync();
    expect(http.get).toHaveBeenCalledWith('/api/plugins');
    expect(status.lines).toMatchObject({
      hub: 'Test Hub · 2.4.2 · 64 MB RAM',
      remotes: 'Harmony Ultimate · 87% · in sync · Bluetooth remote connected',
      bluetooth: '1 host connected · keyboard ready',
      integrations: 'MQTT connected · 192.0.2.50 · Home Assistant',
      // The plugin list did not answer: the row says nothing rather than something wrong.
      plugins: undefined,
      system: 'Up 2 d 3 h · 4.0 MB free',
      hubs: 'This Hub',
      app: 'Dark · English',
    });
  });

  it.each([
    [pluginsFixture, '3 installed'],
    [{ ...pluginsFixture, plugins: pluginsFixture.plugins.slice(0, 1) }, '1 installed'],
    [{ ...pluginsFixture, plugins: [] }, 'None installed'],
  ])('counts the plugins the Hub lists', async (plugins, line) => {
    const { status } = setup({}, null, plugins);
    status.load();
    await vi.waitFor(() => expect(status.lines.plugins).toBe(line));
  });

  it.each([
    [27648, 'Test Hub · 2.4.2 · 32 MB RAM'],
    [131072, 'Test Hub · 2.4.2'],
    [null, 'Test Hub · 2.4.2'],
  ])('shows RAM class only for the 32 and 64 MB bands (%s)', async (memTotalKb, expected) => {
    const { status } = setup({}, null, undefined, memTotalKb);
    status.load();
    await vi.waitFor(() => expect(status.lines.system).toBe('Up 2 d 3 h · 4.0 MB free'));
    expect(status.lines.hub).toBe(expected);
  });

  it('says what is off, and an update to install', () => {
    const { status } = setup(
      {
        rfStatus: { ...rfStatusFixture, running: false },
        btStatus: btStatusStoppedFixture,
        mqttStatus: mqttStatusDisabledFixture,
      },
      { kind: 'update', version: '4.1.0', releaseUrl: null },
    );
    expect(status.lines).toMatchObject({
      hub: 'Test Hub · 2.4.2 · Update available',
      remotes: 'RF receiver off',
      bluetooth: 'Bluetooth off',
      integrations: 'MQTT off',
    });
  });

  it('counts the updates, the plugins once their catalog was read', () => {
    expect(setup().status.lines.updates).toBe('Hub and remotes up to date');
    const read = { count: 0, run: null, plugins: [] };
    expect(setup({}, null, undefined, 59964, read).status.lines.updates).toBe('Up to date');
    const three = { count: 3, run: null, plugins: [] };
    expect(setup({}, null, undefined, 59964, three).status.lines.updates).toBe(
      '3 updates available',
    );
    const running = { count: 3, run: {}, plugins: [] };
    expect(setup({}, null, undefined, 59964, running).status.lines.updates).toBe('Updating');
  });

  it('tells that the Hub went back from an update rather than offering it', () => {
    const offer = { kind: 'update', version: '4.1.0', releaseUrl: null, rolledBack: true } as const;
    const back = { version: '4.1.0', to: '4.0.0', reason: 'starts' };
    const { lines } = setup({}, offer, undefined, null, undefined, back).status;
    expect(lines.hub).toBe('Test Hub · 2.4.2');
    expect(lines.updates).toBe('Version 4.1.0 did not work: back to 4.0.0.');
  });

  it('counts the remotes when more than one is paired', () => {
    expect(setup({ rfStatus: rfStatusFixture, btStatus: noBle }).status.lines.remotes).toBe(
      '2 remotes',
    );
  });

  it('leaves a USB dongle out of the remotes, and names a remote without a screen alone', () => {
    const [ultimate, companion] = rfStatusFixture.slots;
    const rfStatus = (...slots: unknown[]) =>
      ({ ...rfStatusFixture, slots }) as typeof rfStatusFixture;
    const dongle = { ...companion, model: 'usb_dongle' };

    expect(
      setup({ rfStatus: rfStatus(ultimate, dongle), btStatus: noBle }).status.lines.remotes,
    ).toBe('Harmony Ultimate · 87% · in sync');
    expect(setup({ rfStatus: rfStatus(companion), btStatus: noBle }).status.lines.remotes).toBe(
      'Harmony Companion',
    );
  });

  it('says how the Bluetooth remote is, as the legacy badge did', () => {
    const lines = (btStatus: StatusHub['btStatus'], rfStatus: StatusHub['rfStatus'] = oneRemote) =>
      setup({ btStatus, rfStatus }).status.lines;
    const paired = { ...btStatusFixture, remote: { connected: false, addr: '11:22:33:44:55:66' } };
    const none = { ...btStatusFixture, remote: { connected: false, addr: '00:00:00:00:00:00' } };
    const noRemote = { ...rfStatusFixture, slots: [] };

    expect(lines(paired).remotes).toBe(
      'Harmony Ultimate · 87% · in sync · Bluetooth remote paired',
    );
    expect(lines(none).remotes).toBe('Harmony Ultimate · 87% · in sync');
    // No Harmony remote is no news next to a Bluetooth one; none at all says so.
    expect(lines(btStatusFixture, noRemote).remotes).toBe('Bluetooth remote connected');
    expect(lines(none, noRemote).remotes).toBe('No remote paired');
    // The RF receiver off still says so; Bluetooth off has no remote to tell.
    expect(lines(btStatusFixture, { ...rfStatusFixture, running: false }).remotes).toBe(
      'RF receiver off · Bluetooth remote connected',
    );
    expect(lines({ ...btStatusFixture, running: false }).remotes).toBe(
      'Harmony Ultimate · 87% · in sync',
    );
  });

  it('says the keyboard is ready only with a host connected', () => {
    const noHost = {
      ...btStatusFixture,
      hosts: btStatusFixture.hosts.map((host) => ({ ...host, connected: false })),
    };
    expect(setup({ btStatus: noHost }).status.lines.bluetooth).toBe('No host connected');
  });

  it('says nothing before the Hub has sent its state', () => {
    const { status } = setup({ snapshot: null, rfStatus: null, btStatus: null, mqttStatus: null });
    expect(status.lines).toMatchObject({
      hub: undefined,
      remotes: undefined,
      bluetooth: undefined,
      integrations: undefined,
    });
  });
});
