import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import { HubError } from '../../../lib/services/http';
import type { RfHttp } from '../../../lib/services/rf';
import type {
  ConfigFileName,
  HubServices,
  HubSnapshot,
  RfOtaState,
  RfSlot,
  RfStatus,
  RfStatusEvent,
} from '../../../lib/services/types';
import { rfStatusFixture, rfStatusStoppedFixture } from '../../../test/fixtures/rfStatus';
import RemotesScreen from './RemotesScreen.svelte';

const [ultimate, companion] = rfStatusFixture.slots as [RfSlot, RfSlot];
const dongle: RfSlot = { ...companion, slot: 3, model: 'usb_dongle', model_name: 'USB dongle' };

function rf(extra: Partial<RfStatus> = {}, slot1: Partial<RfSlot> = {}): RfStatusEvent {
  return { ...rfStatusFixture, slots: [{ ...ultimate, ...slot1 }, companion], ...extra };
}

function ota(state: Partial<RfOtaState>): Partial<RfStatus> {
  return { ota: { ...(rfStatusFixture.ota as RfOtaState), ...state } };
}

function setup({
  status = rf(),
  mapping = (): unknown => ({ activities: { '1': { Home: {} } } }),
  services = { ok: true, rf_enabled: true, rf_running: true, bt_enabled: true, bt_running: true },
  hubVersion = '4.0.1',
  refuse = null as HubError | null,
  pollMs = 60_000,
  synced = { status: 'synced' } as unknown,
}: {
  status?: RfStatus;
  mapping?: (path: string) => unknown;
  services?: HubServices;
  hubVersion?: string;
  refuse?: HubError | null;
  /** null: the page's own interval. */
  pollMs?: number | null;
  synced?: unknown;
} = {}) {
  const posts: string[] = [];
  const bodies: unknown[] = [];
  const http = {
    get: vi.fn(async (path: string) => {
      // A copy, as each read gets from the Hub.
      if (path.startsWith('/api/rf-mapping?')) return mapping(path);
      if (path === '/api/services') return { ...services };
      return path === '/api/rf/sync' ? synced : status;
    }),
    post: vi.fn(async (path: string, body?: unknown) => {
      if (refuse) throw refuse;
      posts.push(path);
      bodies.push(body);
      return { ok: true };
    }),
  };
  const hub = $state({
    rfStatus: null as RfStatusEvent | null,
    configRevisions: { remote_map: 1, activities: 0 },
    staleFiles: [] as ConfigFileName[],
    snapshot: { hub: { version: hubVersion } } as HubSnapshot,
  });
  const snackbar = { show: vi.fn() };
  const { unmount } = render(RemotesScreen, {
    http: http as unknown as RfHttp,
    hub,
    snackbar,
    ...(pollMs === null ? {} : { pollMs }),
  });
  return { http, hub, posts, bodies, snackbar, unmount };
}

const slotGroup = (slot: number) => screen.getByRole('list', { name: `Slot ${slot}` });

describe('RemotesScreen', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('reads the status again every 5 s for the link counters, and stops when the page goes', async () => {
    vi.useFakeTimers();
    try {
      const { http, unmount } = setup({ pollMs: null });
      const reads = () => http.get.mock.calls.filter(([path]) => path === '/api/rf/status').length;
      expect(reads()).toBe(1);

      await vi.advanceTimersByTimeAsync(5000);
      expect(reads()).toBe(2);

      unmount();
      await vi.advanceTimersByTimeAsync(15_000);
      expect(reads()).toBe(2);
    } finally {
      vi.useRealTimers();
    }
  });

  it('shows the receiver and one card per slot, paired or empty', async () => {
    setup();

    expect(await screen.findByText('Harmony Ultimate')).toBeTruthy();
    expect(screen.getByText('v1.00')).toBeTruthy();
    expect(screen.getByText('A1B2C3D4')).toBeTruthy();
    expect(screen.getByText('Closed')).toBeTruthy();

    const first = within(slotGroup(1));
    expect(first.getByText('Slot 1 · 87% · in sync')).toBeTruthy();
    expect(first.getByText('2.4.2')).toBeTruthy();
    expect(first.getByText('v34 · in sync')).toBeTruthy();
    expect(first.getByText('87% · 3.98 V')).toBeTruthy();
    expect(first.getByText(/1,520 frames received · 97% of 412 acknowledged/)).toBeTruthy();
    expect(first.getByText(/3 of 640 key presses lost/)).toBeTruthy();
    expect(first.getByText('12345678')).toBeTruthy();
    expect(first.getByRole('link', { name: 'Settings' })).toHaveAttribute(
      'href',
      '#/settings/remotes/1',
    );

    // A Companion sends keys only: no firmware, battery or settings.
    const second = within(slotGroup(2));
    expect(second.getByText('Harmony Companion')).toBeTruthy();
    expect(second.queryByText('Firmware')).toBeNull();
    expect(second.queryByRole('link', { name: 'Settings' })).toBeNull();
    // Every remote has its button map.
    expect(second.getByRole('link', { name: 'Button map' })).toHaveAttribute(
      'href',
      '#/settings/remotes/2/buttons',
    );

    for (const slot of [3, 4, 5, 6]) {
      expect(
        within(slotGroup(slot)).getByRole('button', { name: `Pair a remote to slot ${slot}` }),
      ).toBeTruthy();
    }
  });

  it('shows a remote that waits for its settings as out of sync', async () => {
    setup({ status: rf({ hub_config_version: 35 }, { in_sync: false }) });

    const first = within(await screen.findByRole('list', { name: 'Slot 1' }));
    expect(await first.findByText('v34 / v35 · update pending')).toBeTruthy();
  });

  it('pairs into the chosen slot and cancels the pairing window', async () => {
    const { hub, posts, snackbar } = setup();
    await screen.findByText('Harmony Ultimate');

    await userEvent.click(screen.getByRole('button', { name: 'Pair a remote to slot 4' }));
    expect(posts).toEqual(['/api/rf/pair?slot=4']);
    expect(snackbar.show).toHaveBeenCalledWith('Pairing open for slot 4.');

    hub.rfStatus = rf({ pairing_active: true });
    expect(
      await screen.findByText('Open for 30 seconds: the next remote joins slot 4'),
    ).toBeTruthy();
    await userEvent.click(screen.getByRole('button', { name: 'Cancel pairing' }));
    expect(posts).toEqual(['/api/rf/pair?slot=4', '/api/rf/stop-pair']);
  });

  it('offers button setup after pairing even when the new remote reports in sync', async () => {
    const mapping = vi.fn((path: string) =>
      path.endsWith('=4') ? { ok: true, mappings: [] } : { activities: { '1': { Home: {} } } },
    );
    const { hub, posts } = setup({ mapping });
    await screen.findByText('Harmony Ultimate');
    await userEvent.click(screen.getByRole('button', { name: 'Pair a remote to slot 4' }));
    const slots = [
      ultimate,
      companion,
      { ...ultimate, slot: 4, rf_address: 'ABCDEF01', in_sync: true },
    ];
    hub.rfStatus = rf({ slots });
    const link = await within(slotGroup(4)).findByRole('link', { name: /No buttons assigned/ });
    expect(link).toHaveAttribute('href', '#/settings/remotes/4/buttons');
    hub.rfStatus = rf({
      slots: slots.map((s) => ({
        ...s,
        battery: { ...ultimate.battery!, percent: 65 },
        link: { ...ultimate.link!, frames_rx: 1720 },
      })),
    });
    await tick();
    expect(mapping.mock.calls.filter(([path]) => path.endsWith('=4'))).toHaveLength(1);
    expect(posts).toEqual(['/api/rf/pair?slot=4']);
    hub.rfStatus = rf();
    await tick();
    expect(screen.queryByText(/No buttons assigned/)).toBeNull();
  });

  it('keeps the button hints without rereading maps on the first snapshot', async () => {
    const mapping = vi.fn(() => ({ ok: true, mappings: [] }));
    const { hub } = setup({ mapping });
    await waitFor(() => expect(screen.getAllByText('No buttons assigned.')).toHaveLength(2));
    hub.snapshot = { ...hub.snapshot, config: { files: { remote_map: 100 } } };
    await tick();
    expect(mapping).toHaveBeenCalledTimes(2);
    expect(screen.getAllByText('No buttons assigned.')).toHaveLength(2);
  });

  it('follows Hub map changes and reconnects for both touch and screenless slots', async () => {
    let empty = true;
    const mapping = vi.fn(() =>
      empty ? { ok: true, mappings: [] } : { activities: { '1': { Home: {} } } },
    );
    const { hub } = setup({ mapping });
    await waitFor(() => expect(screen.getAllByText('No buttons assigned.')).toHaveLength(2));
    hub.snapshot = { ...hub.snapshot, config: { files: { remote_map: 100 } } };
    await tick();
    hub.configRevisions = {
      ...hub.configRevisions,
      activities: hub.configRevisions.activities + 1,
    };
    await tick();
    expect(mapping).toHaveBeenCalledTimes(2);
    empty = false;
    hub.configRevisions = {
      ...hub.configRevisions,
      remote_map: hub.configRevisions.remote_map + 1,
    };
    await waitFor(() => expect(mapping).toHaveBeenCalledTimes(4));
    expect(screen.queryByText('No buttons assigned.')).toBeNull();
    empty = true;
    hub.staleFiles = ['activities', 'remote_map'];
    await waitFor(() => expect(screen.getAllByText('No buttons assigned.')).toHaveLength(2));
    expect(mapping).toHaveBeenCalledTimes(6);
    hub.staleFiles = ['remote_map'];
    await tick();
    expect(mapping).toHaveBeenCalledTimes(6);
    hub.snapshot = { ...hub.snapshot, config: { files: { remote_map: 123 } } };
    await waitFor(() => expect(mapping).toHaveBeenCalledTimes(8));
    hub.snapshot = { ...hub.snapshot, config: { files: { remote_map: 123 } } };
    hub.staleFiles = ['remote_map'];
    await tick();
    expect(mapping).toHaveBeenCalledTimes(8);
    hub.staleFiles = [];
    await tick();
    expect(mapping).toHaveBeenCalledTimes(8);
    hub.staleFiles = ['remote_map'];
    await waitFor(() => expect(mapping).toHaveBeenCalledTimes(10));
  });

  it('invalidates each part of the remote identity and ignores a late response', async () => {
    let resolve!: (map: unknown) => void;
    const mapping = vi.fn<(path: string) => unknown>(() => ({ ok: true, mappings: [] }));
    const { hub } = setup({ mapping, status: rf({ slots: [ultimate] }) });
    await screen.findByText('No buttons assigned.');
    let current = { ...ultimate };
    mapping.mockImplementationOnce(
      () =>
        new Promise((done) => {
          resolve = done;
        }),
    );
    current = { ...current, config_version: 35 };
    hub.rfStatus = rf({ slots: [current] });
    await tick();
    expect(mapping).toHaveBeenCalledTimes(2);
    expect(screen.queryByText('No buttons assigned.')).toBeNull();
    current = { ...current, rf_address: 'AABB1234' };
    hub.rfStatus = rf({ slots: [current] });
    await screen.findByText('No buttons assigned.');
    expect(mapping).toHaveBeenCalledTimes(3);
    resolve({ activities: { '1': { Home: {} } } });
    await new Promise((done) => setTimeout(done, 0));
    expect(screen.getByText('No buttons assigned.')).toBeTruthy();
    current = { ...current, address: 'AABB1234' };
    hub.rfStatus = rf({ slots: [current] });
    await tick();
    expect(mapping).toHaveBeenCalledTimes(4);
    hub.rfStatus = rf({ slots: [current], hub_rf_address: 'FF012345' });
    await tick();
    expect(mapping).toHaveBeenCalledTimes(5);
  });

  it('does not interpret an unreadable map as an empty remote', async () => {
    const mapping = vi.fn(() => {
      throw new Error('offline');
    });
    setup({ mapping });
    await screen.findByText('Harmony Ultimate');
    await waitFor(() => expect(mapping).toHaveBeenCalled());
    expect(screen.queryByText(/No buttons assigned/)).toBeNull();
  });

  it('names no slot for a pairing window it did not open', async () => {
    const { hub } = setup({ refuse: new HubError('http', 'RF OTA in progress', { status: 409 }) });
    await screen.findByText('Harmony Ultimate');

    await userEvent.click(screen.getByRole('button', { name: 'Pair a remote to slot 4' }));
    // Another client opens the window: the next remote does not go to slot 4.
    hub.rfStatus = rf({ pairing_active: true });
    expect(await screen.findByText('Open for 30 seconds')).toBeTruthy();
  });

  it('wakes, puts to sleep and pulls the settings of a remote from its menu', async () => {
    const { posts } = setup();
    await screen.findByText('Harmony Ultimate');
    const menu = () => within(slotGroup(1)).getByRole('button', { name: 'Actions for slot 1' });

    await userEvent.click(menu());
    await userEvent.click(screen.getByRole('menuitem', { name: 'Wake' }));
    await userEvent.click(menu());
    await userEvent.click(screen.getByRole('menuitem', { name: 'Sleep' }));
    await userEvent.click(menu());
    await userEvent.click(screen.getByRole('menuitem', { name: 'Get its settings' }));
    const dialog = await screen.findByRole('dialog', {
      name: 'Get the settings of the remote in slot 1?',
    });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Get its settings' }));

    expect(posts).toEqual([
      '/api/rf/wake?slot=1',
      '/api/rf/sleep?slot=1',
      '/api/rf/pull-config?slot=1',
    ]);
  });

  it('unpairs a remote and every remote only once confirmed', async () => {
    const { posts, snackbar } = setup();
    await screen.findByText('Harmony Ultimate');

    await userEvent.click(within(slotGroup(1)).getByRole('button', { name: 'Actions for slot 1' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Unpair' }));
    let dialog = await screen.findByRole('alertdialog', { name: 'Unpair Harmony Ultimate?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(posts).toEqual([]);

    await userEvent.click(within(slotGroup(1)).getByRole('button', { name: 'Actions for slot 1' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Unpair' }));
    dialog = await screen.findByRole('alertdialog', { name: 'Unpair Harmony Ultimate?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Unpair' }));
    expect(posts).toEqual(['/api/rf/unpair?slot=1']);
    await waitFor(() => expect(snackbar.show).toHaveBeenCalledWith('Slot 1 is free.'));

    await userEvent.click(screen.getByRole('button', { name: 'Unpair all' }));
    dialog = await screen.findByRole('alertdialog', { name: 'Unpair every remote?' });
    expect(
      within(dialog).getByText('2 remotes stop working with this Hub until they are paired again.'),
    ).toBeTruthy();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Unpair all' }));
    expect(posts).toEqual(['/api/rf/unpair?slot=1', '/api/rf/unpair?slot=0']);
  });

  it.each([
    [
      [ultimate, dongle],
      '1 remote stops working with this Hub until it is paired again. The USB dongle is unpaired too.',
    ],
    [[dongle], 'The USB dongle is unpaired too.'],
  ])('names a USB dongle apart from the remotes before unpairing all', async (slots, text) => {
    setup({ status: { ...rfStatusFixture, slots } });
    await screen.findByText('USB dongle');

    await userEvent.click(screen.getByRole('button', { name: 'Unpair all' }));
    const dialog = await screen.findByRole('alertdialog', { name: 'Unpair every remote?' });
    expect(within(dialog).getByText(text)).toBeTruthy();
  });

  it('points an offered update to the Updates screen, then follows it and locks the RF actions', async () => {
    const { hub, posts } = setup({ status: rf({}, { ota_available: true }), hubVersion: '4.1.0' });
    const first = within(await screen.findByRole('list', { name: 'Slot 1' }));

    // Remotes update from the Updates screen, after the Hub: the card only links to it.
    expect(first.queryByRole('button', { name: 'Update' })).toBeNull();
    expect(first.getByRole('link', { name: /Update available: 4\.1\.0/ })).toHaveAttribute(
      'href',
      '#/settings/updates',
    );

    hub.rfStatus = rf(ota({ slot: 1, status: 3 }), { ota_available: true });
    expect(await first.findByText('Downloading and checking the update…')).toBeTruthy();
    expect(posts).toEqual([]);
    // The Hub syncs nothing during an update and its push worker skips a push from the download on.
    expect(screen.getByRole('button', { name: 'Sync now' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Push settings' })).toBeDisabled();

    hub.rfStatus = rf(
      ota({
        in_progress: true,
        slot: 1,
        status: 1,
        sent_chunks: 45,
        total_chunks: 100,
        sent_bytes: 46080,
        total_bytes: 102400,
      }),
      { ota_available: true },
    );
    expect(await first.findByText('Sending the update: 45% (45 of 100 KB)')).toBeTruthy();
    // One live region for the page, said again on a new phase only: not on each chunk.
    const live = document.querySelectorAll('[aria-live="polite"]');
    expect(live).toHaveLength(1);
    expect(live[0]).toHaveTextContent('Sending the update to the remote in slot 1.');
    expect(first.getByRole('progressbar', { name: 'Update of slot 1' })).toHaveAttribute(
      'aria-valuenow',
      '45',
    );
    expect(screen.getByText('Locked while the remote in slot 1 updates.')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Pair a remote to slot 3' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Unpair all' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Push settings' })).toBeDisabled();
    // Each card's own actions too, the slot updating and the others alike; its Refresh stays.
    for (const slot of [1, 2]) {
      await userEvent.click(
        within(slotGroup(slot)).getByRole('button', { name: `Actions for slot ${slot}` }),
      );
      expect(screen.getByRole('menuitem', { name: 'Unpair' })).toBeDisabled();
      expect(screen.getByRole('menuitem', { name: 'Refresh' })).toBeEnabled();
      await userEvent.keyboard('{Escape}');
    }
    await userEvent.click(within(slotGroup(1)).getByRole('button', { name: 'Actions for slot 1' }));
    for (const name of ['Wake', 'Sleep', 'Get its settings']) {
      expect(screen.getByRole('menuitem', { name })).toBeDisabled();
    }
    await userEvent.keyboard('{Escape}');

    // Back to idle without a result: the transfer stopped.
    hub.rfStatus = rf({}, { ota_available: true });
    expect(
      await first.findByText('The update stopped before the end. Update again to resume it.'),
    ).toBeTruthy();
    expect(live[0]).toHaveTextContent('The update of the remote in slot 1 stopped before the end.');

    // Resumed and installed: the card ends on the version the remote reports.
    hub.rfStatus = rf(ota({ in_progress: true, slot: 1, status: 1, total_chunks: 100 }), {
      ota_available: true,
    });
    expect(await first.findByText(/Sending the update/)).toBeTruthy();
    hub.rfStatus = rf(ota({ slot: 1, status: 2 }), { ota_available: true });
    expect(await first.findByText(/Wait about a minute/)).toBeTruthy();
    hub.rfStatus = rf({}, { ota_available: false, sw_version: '4.1.0' });
    expect(await first.findByText(/^Up to date in 4\.1\.0 · /)).toBeTruthy();
    expect(first.queryByText(/The update stopped/)).toBeNull();
  });

  it('does not call an update stopped when the remote already reports the new version', async () => {
    const { hub } = setup({ status: rf({}, { ota_available: true }) });
    const first = within(await screen.findByRole('list', { name: 'Slot 1' }));

    hub.rfStatus = rf(
      ota({ in_progress: true, slot: 1, status: 1, sent_chunks: 9000, total_chunks: 9736 }),
      { ota_available: true },
    );
    expect(await first.findByText(/Sending the update/)).toBeTruthy();

    // The next read already has the new version: no read saw "installing" in between, and the
    // Hub's chunk count stays a little under the total after resends.
    hub.rfStatus = rf(
      ota({ in_progress: false, slot: 1, status: 2, sent_chunks: 9733, total_chunks: 9736 }),
      { ota_available: false, sw_version: '4.0.1' },
    );
    await waitFor(() => expect(first.queryByText(/Sending the update/)).toBeNull());
    expect(first.queryByText(/The update stopped/)).toBeNull();
    expect(document.querySelector('[aria-live="polite"]')).not.toHaveTextContent(/stopped/);
    expect(first.queryByRole('button', { name: 'Update' })).toBeNull();
  });

  it('keeps a pushed status over an older read that answers after it', async () => {
    const { http, hub } = setup({ status: rf({}, { ota_available: true }) });
    const first = within(await screen.findByRole('list', { name: 'Slot 1' }));
    let answer: (status: RfStatus) => void = () => {};
    http.get.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    hub.rfStatus = rf(ota({ in_progress: true, slot: 1, status: 1, total_chunks: 100 }), {
      ota_available: true,
    });
    expect(await first.findByText(/Sending the update/)).toBeTruthy();
    answer(rf({}, { ota_available: true }));
    await tick();

    expect(first.getByText(/Sending the update/)).toBeTruthy();
    expect(first.queryByText(/The update stopped/)).toBeNull();
  });

  it('says a sync the Hub did not send failed, not done', async () => {
    const { snackbar } = setup({ synced: { status: 'ota_in_progress', ok: true } });
    await screen.findByText('Harmony Ultimate');

    await userEvent.click(screen.getByRole('button', { name: 'Sync now' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('The action failed: RF OTA in progress', {
        duration: 8000,
      }),
    );
    expect(snackbar.show).not.toHaveBeenCalledWith('The remotes show the current activity again.');
  });

  it('shows why an update failed', async () => {
    setup({ status: rf(ota({ slot: 1, status: -1, error: 'Chunk 4 ACK timeout (can resume)' })) });

    expect(
      await screen.findByText('The update failed: Chunk 4 ACK timeout (can resume)'),
    ).toBeTruthy();
  });

  it('says a development build may already be on the remote', async () => {
    setup({
      status: rf({}, { sw_version: '4.0.0', ota_available: true, ota_sent: null }),
      hubVersion: '4.0.0.24',
    });

    expect(
      await screen.findByText(/RF carries three version fields, so a development build/),
    ).toBeTruthy();
  });

  it('sends a remote older than 2.4.0 to USB instead of an update', async () => {
    setup({ status: rf({}, { sw_version: '2.3.0', needs_usb: true, ota_available: false }) });

    expect(await screen.findByText(/Older than 2.4.0: install one update over USB/)).toBeTruthy();
    expect(within(slotGroup(1)).queryByRole('button', { name: 'Update' })).toBeNull();
  });

  it('turns the RF service on when it is off', async () => {
    const { posts, bodies } = setup({
      services: {
        ok: true,
        rf_enabled: false,
        rf_running: false,
        bt_enabled: true,
        bt_running: true,
      },
    });

    await userEvent.click(await screen.findByRole('button', { name: 'Turn on' }));
    expect(posts).toEqual(['/api/services/rf-toggle']);
    expect(bodies).toEqual([{ enable: true }]);
  });

  it('drops the RF off banner once another client turned RF on', async () => {
    const services: HubServices = {
      ok: true,
      rf_enabled: false,
      rf_running: false,
      bt_enabled: true,
      bt_running: true,
    };
    const { hub } = setup({ services, status: rfStatusStoppedFixture });
    expect(await screen.findByRole('button', { name: 'Turn on' })).toBeTruthy();

    services.rf_enabled = true;
    hub.rfStatus = rf();
    await waitFor(() => expect(screen.queryByRole('button', { name: 'Turn on' })).toBeNull());
  });

  it('forgets the slots of a Hub the app left', async () => {
    const { hub } = setup();
    hub.rfStatus = rf();
    expect(await screen.findByText('Harmony Ultimate')).toBeTruthy();

    hub.rfStatus = null;
    await waitFor(() => expect(screen.queryByText('Harmony Ultimate')).toBeNull());
  });

  it('pushes the settings to the remotes from its own button, then reads the status again', async () => {
    const { http, posts, snackbar } = setup();
    await screen.findByText('Harmony Ultimate');
    const reads = () => http.get.mock.calls.filter(([path]) => path === '/api/rf/status').length;
    const before = reads();

    await userEvent.click(screen.getByRole('button', { name: 'Push settings' }));

    expect(posts).toEqual(['/api/rf/push-config']);
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('Settings sent to the remotes.'),
    );
    expect(reads()).toBe(before + 1);
  });

  it('reports a failed read only when Refresh asked for it', async () => {
    const { http, snackbar } = setup();
    await screen.findByText('Harmony Ultimate');
    http.get.mockRejectedValue(new HubError('network', 'Cannot reach the Hub'));

    await userEvent.click(screen.getByRole('button', { name: 'Push settings' }));
    await waitFor(() => expect(http.get).toHaveBeenCalledWith('/api/rf/status'));
    expect(snackbar.show).not.toHaveBeenCalledWith(expect.stringContaining('Cannot reach'), {
      duration: 8000,
    });

    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('The action failed: Cannot reach the Hub', {
        duration: 8000,
      }),
    );
    // The page keeps the last status it had.
    expect(screen.getByText('Harmony Ultimate')).toBeTruthy();

    // A card's own Refresh reads the status as the page's does.
    snackbar.show.mockClear();
    await userEvent.click(within(slotGroup(1)).getByRole('button', { name: 'Actions for slot 1' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Refresh' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('The action failed: Cannot reach the Hub', {
        duration: 8000,
      }),
    );
  });

  it('shows the Hub refusing an action', async () => {
    const refuse = new HubError('http', 'RF OTA in progress', { status: 409 });
    const { snackbar } = setup({ refuse });
    await screen.findByText('Harmony Ultimate');

    await userEvent.click(screen.getByRole('button', { name: 'Push settings' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('The action failed: RF OTA in progress', {
        duration: 8000,
      }),
    );
  });
});
