import { flushSync } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import type { HubSnapshot } from '../../lib/services/types';
import { btStatusFixture, btStatusStoppedFixture } from '../../test/fixtures/btStatus';
import { mqttStatusDisabledFixture, mqttStatusFixture } from '../../test/fixtures/mqttStatus';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import type { UpdateOffer } from '../../lib/services/update';
import { mockHubHttp } from '../../test/mock-hub-http';
import { SettingsStatus, type StatusHub } from './status-lines.svelte';

const oneRemote = {
  ...rfStatusFixture,
  slots: rfStatusFixture.slots.map((slot, index) => ({ ...slot, active: index === 0 })),
};

function setup(hub: Partial<StatusHub> = {}, offer: UpdateOffer | null = null) {
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      switch (path) {
        case '/api/status':
          return { uptime_sec: 2 * 86_400 + 3 * 3_600, free_kb: 3072, cache_free_kb: 1024 };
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
    { offer, following: false },
    http,
    { active: null },
    { preference: 'dark' },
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
      hub: 'Test Hub · 2.4.2',
      remotes: 'Harmony Ultimate · 87% · in sync',
      bluetooth: '1 host connected',
      integrations: 'MQTT connected · 192.0.2.50 · Home Assistant',
      // The plugin list did not answer: the row says nothing rather than something wrong.
      plugins: undefined,
      system: 'Up 2 d 3 h · 4.0 MB free',
      hubs: 'This Hub',
      app: 'Dark · English',
    });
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

  it('counts the remotes when more than one is paired', () => {
    expect(setup({ rfStatus: rfStatusFixture }).status.lines.remotes).toBe('2 remotes');
  });

  it('leaves a USB dongle out of the remotes, and names a remote without a screen alone', () => {
    const [ultimate, companion] = rfStatusFixture.slots;
    const rfStatus = (...slots: unknown[]) =>
      ({ ...rfStatusFixture, slots }) as typeof rfStatusFixture;
    const dongle = { ...companion, model: 'usb_dongle' };

    expect(setup({ rfStatus: rfStatus(ultimate, dongle) }).status.lines.remotes).toBe(
      'Harmony Ultimate · 87% · in sync',
    );
    expect(setup({ rfStatus: rfStatus(companion) }).status.lines.remotes).toBe('Harmony Companion');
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
