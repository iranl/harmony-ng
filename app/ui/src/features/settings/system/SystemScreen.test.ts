import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubError } from '../../../lib/services/http';
import type {
  DiskSpace,
  HubLogs,
  HubServices,
  LogSource,
  SystemInfo,
} from '../../../lib/services/types';
import { activitiesFixture } from '../../../test/fixtures/activities';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import LogsSection from './LogsSection.svelte';
import RevertSection from './RevertSection.svelte';
import ServicesSection from './ServicesSection.svelte';
import SystemScreen from './SystemScreen.svelte';
import { mockHubHttp } from '../../../test/mock-hub-http';

const KERNEL_6 = 'Linux version 6.18.65-harmony (harmony@harmony-ng) (gcc 12.4.0) #1 Thu Dec 10';

const info: SystemInfo = {
  ok: true,
  uptime: '1d 4h 12m (101520s)',
  loadavg: '0.42 0.30 0.25 1/80 1234',
  kernel: KERNEL_6,
  firmware: '4.15.206',
  version: '4.0.0',
  commit: 'abc1234',
  build_time: '2026-12-10',
  mem_total_kb: 61440,
  mem_free_kb: 10240,
  mem_available_kb: 30720,
  zram_available: true,
  swap_total_kb: 32768,
  swap_free_kb: 24576,
  swap_used_kb: 8192,
  log_level: 1,
};

const disk: DiskSpace = {
  ok: true,
  total_kb: 102400,
  free_kb: 51200,
  used_kb: 51200,
  cache_total_kb: 20480,
  cache_free_kb: 10240,
  cache_used_kb: 10240,
  cache_shared: false,
};

/** The Hub's System page reads; a test overrides one with `answers`. */
function fakeHub(answers: Record<string, unknown> = {}) {
  let services: HubServices = {
    ok: true,
    rf_enabled: true,
    rf_running: true,
    bt_enabled: false,
    bt_running: false,
  };
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path in answers) {
        const answer = answers[path];
        if (answer instanceof Error) throw answer;
        return answer;
      }
      const source = /^\/api\/logs\?source=(\w+)$/.exec(path)?.[1] as LogSource | undefined;
      if (source) return { ok: true, source, logs: `${source} line` } satisfies HubLogs;
      switch (path) {
        case '/api/system-info':
          return info;
        case '/api/disk-space':
          return disk;
        case '/api/services':
          return services;
        case '/api/activities':
          return activitiesFixture;
        case '/api/kernel-packages':
          return { ok: true, build: '', packages: [], busy: false, message: '' };
      }
      throw new HubError('http', `unexpected GET ${path}`, { status: 404 });
    },
    async (path: string, body: Record<string, unknown>): Promise<unknown> => {
      const toggle = /^\/api\/services\/(rf|bt)-toggle$/.exec(path)?.[1];
      if (toggle)
        services = {
          ...services,
          [`${toggle}_enabled`]: body.enable,
          [`${toggle}_running`]: body.enable,
        };
      if (body.action === 'log_level')
        return { ok: true, log_level: body.logLevel, rf_applied: false };
      return { ok: true };
    },
  );
  return http;
}

/** The Hub's devices as the shared inventory holds them. */
const inventory = () => ({ devices: inventoryFixture.devices, follow: vi.fn() });

afterEach(() => {
  appSnackbar().clear();
  vi.useRealTimers();
});

describe('SystemScreen', () => {
  it('shows the status, the storage and the system the Hub reports', async () => {
    const http = fakeHub();
    const devices = inventory();
    render(SystemScreen, {
      http: http,
      inventory: devices,
      hub: {
        activityState: { activity: activitiesFixture.activities[0].id } as never,
        connection: 'connected',
      },
    });
    const status = await screen.findByRole('list', { name: 'Status' });
    await waitFor(() => expect(within(status).getByText('1 d 4 h')).toBeInTheDocument());
    const activity = activitiesFixture.activities[0];
    await waitFor(() =>
      expect(within(status).getByText(`${activity.name} (${activity.id})`)).toBeInTheDocument(),
    );
    const commands = inventoryFixture.devices.reduce((sum, d) => sum + d.commands.length, 0);
    expect(within(status).getByText(String(commands))).toBeInTheDocument();
    expect(within(status).getByText(String(inventoryFixture.devices.length))).toBeInTheDocument();
    expect(devices.follow).toHaveBeenCalledTimes(1);

    const storage = screen.getByRole('list', { name: 'Storage' });
    expect(within(storage).getByText('50.0 MB used of 100.0 MB')).toBeInTheDocument();
    expect(within(storage).getByText('10.0 MB free')).toBeInTheDocument();

    const system = screen.getByRole('list', { name: 'System' });
    expect(within(system).getByText('6.18.65-harmony')).toBeInTheDocument();
    expect(within(system).getByText('0.42 0.30 0.25')).toBeInTheDocument();
    expect(within(system).getByText('8.0 MB of 32.0 MB used (25%)')).toBeInTheDocument();
    expect(within(system).getByText('4.15.206')).toBeInTheDocument();
    expect(within(system).getByText('10.0 MB free of 60.0 MB')).toBeInTheDocument();
    expect(within(system).getByText('30.0 MB available')).toBeInTheDocument();
    // Linux 6.18 goes back to the stock firmware over SSH only.
    expect(screen.getByRole('button', { name: 'Revert' })).toBeDisabled();
  });

  it('leaves out a cache that shares the data partition', async () => {
    render(SystemScreen, {
      http: fakeHub({
        '/api/disk-space': { ...disk, cache_shared: true },
      }),
      hub: { activityState: null, connection: 'connected' },
      inventory: inventory(),
    });
    const storage = await screen.findByRole('list', { name: 'Storage' });
    await waitFor(() => expect(within(storage).getByText('Data')).toBeInTheDocument());
    expect(within(storage).queryByText('Cache')).toBeNull();
  });

  it('reads the storage again on its own Refresh', async () => {
    const http = fakeHub();
    render(SystemScreen, {
      http,
      hub: { activityState: null, connection: 'connected' },
      inventory: inventory(),
    });
    const storage = await screen.findByRole('list', { name: 'Storage' });
    await waitFor(() =>
      expect(within(storage).getByText('50.0 MB used of 100.0 MB')).toBeInTheDocument(),
    );
    http.get.mockImplementation(async (path: string) =>
      path === '/api/disk-space' ? { ...disk, used_kb: 61440, free_kb: 40960 } : info,
    );

    // The first Refresh is the storage's, under its list; the second the system's.
    await userEvent.click(screen.getByRole('button', { name: 'Refresh Storage' }));
    expect(await within(storage).findByText('60.0 MB used of 100.0 MB')).toBeInTheDocument();
    expect(http.get).toHaveBeenLastCalledWith('/api/disk-space');
  });

  it('says when the Hub does not answer, and reads again on Refresh', async () => {
    const http = fakeHub({ '/api/system-info': new HubError('network', 'down') });
    render(SystemScreen, {
      http: http,
      hub: { activityState: null, connection: 'connected' },
      inventory: inventory(),
    });
    expect(
      await screen.findByText('The Hub did not answer: refresh to try again.'),
    ).toBeInTheDocument();
    // No empty list, which a screen reader would still announce.
    expect(screen.queryByRole('list', { name: 'System' })).toBeNull();
    http.get.mockImplementationOnce(async () => info);
    await userEvent.click(screen.getByRole('button', { name: 'Refresh System' }));
    expect(await screen.findByText('6.18.65-harmony')).toBeInTheDocument();
    expect(screen.queryByText('The Hub did not answer: refresh to try again.')).toBeNull();
  });
});

describe('ServicesSection', () => {
  it('turns a service off only after a confirmation that says what stops', async () => {
    const http = fakeHub();
    render(ServicesSection, { http });
    const rf = (await screen.findByText('RF receiver')).closest('li')!;
    expect(within(rf).getByText('Running')).toBeInTheDocument();
    await userEvent.click(within(rf).getByRole('button', { name: 'Turn off RF receiver' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Turn the RF receiver off?' });
    expect(
      within(dialog).getByText('Harmony remotes stop working with the Hub until it is on again.'),
    ).toBeInTheDocument();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(within(rf).getByRole('button', { name: 'Turn off RF receiver' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Turn off' }),
    );
    expect(http.post).toHaveBeenCalledWith('/api/services/rf-toggle', { enable: false });
    await waitFor(() => expect(within(rf).getByText('Off')).toBeInTheDocument());
    expect(within(rf).getByRole('button', { name: 'Turn on RF receiver' })).toBeInTheDocument();
  });

  it('reads a service again until it runs, for a few seconds', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    const http = fakeHub();
    let reads = 0;
    const get = http.get.getMockImplementation()!;
    http.get.mockImplementation(async (path: string) => {
      const answer = await get(path);
      // Bluetooth takes a few seconds to start: the first two reads after the switch say so.
      if (path === '/api/services' && (answer as HubServices).bt_enabled && (reads += 1) <= 2) {
        return { ...(answer as HubServices), bt_running: false };
      }
      return answer;
    });
    render(ServicesSection, { http, retryMs: 1000 });
    const bt = (await screen.findByText('Bluetooth')).closest('li')!;
    await userEvent.click(within(bt).getByRole('button', { name: 'Turn on Bluetooth' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Turn Bluetooth on?' })).getByRole('button', {
        name: 'Turn on',
      }),
    );
    await waitFor(() => expect(within(bt).getByText('On, not running')).toBeInTheDocument());
    await vi.advanceTimersByTimeAsync(2000);
    await waitFor(() => expect(within(bt).getByText('Running')).toBeInTheDocument());
  });

  it('reads a refused service once, without waiting for it to start', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    const http = fakeHub();
    http.post.mockRejectedValueOnce(new HubError('http', 'busy', { status: 409 }));
    render(ServicesSection, { http, retryMs: 1000 });
    const bt = (await screen.findByText('Bluetooth')).closest('li')!;
    await userEvent.click(within(bt).getByRole('button', { name: 'Turn on Bluetooth' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Turn Bluetooth on?' })).getByRole('button', {
        name: 'Turn on',
      }),
    );
    await waitFor(() =>
      expect(within(bt).getByRole('button', { name: 'Turn on Bluetooth' })).toBeEnabled(),
    );
    await vi.advanceTimersByTimeAsync(7000);
    expect(http.get.mock.calls.filter(([path]) => path === '/api/services')).toHaveLength(2);
  });

  it('turns Bluetooth on, and says why when the Hub refuses', async () => {
    const http = fakeHub();
    http.post.mockRejectedValueOnce(new HubError('http', 'busy', { status: 409 }));
    render(ServicesSection, { http });
    const bt = (await screen.findByText('Bluetooth')).closest('li')!;
    await userEvent.click(within(bt).getByRole('button', { name: 'Turn on Bluetooth' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Turn Bluetooth on?' })).getByRole('button', {
        name: 'Turn on',
      }),
    );
    expect(http.post).toHaveBeenCalledWith('/api/services/bt-toggle', { enable: true });
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('The Hub did not change the service: busy'),
    );
  });
});

describe('LogsSection', () => {
  beforeEach(() => vi.useFakeTimers({ shouldAdvanceTime: true }));

  const logGets = (http: ReturnType<typeof fakeHub>) =>
    http.get.mock.calls.filter(([path]) => path.startsWith('/api/logs')).length;

  it('reads the chosen source, and again every few seconds only while auto refresh is on', async () => {
    const http = fakeHub();
    const { unmount } = render(LogsSection, { http, level: 1, refreshMs: 3000 });
    const log = screen.getByRole('region', { name: 'Log text' });
    await waitFor(() => expect(log).toHaveTextContent('daemon line'));

    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Log' }), 'rf');
    await waitFor(() => expect(log).toHaveTextContent('rf line'));
    expect(http.get).toHaveBeenLastCalledWith('/api/logs?source=rf');
    const before = logGets(http);

    await vi.advanceTimersByTimeAsync(9000);
    expect(logGets(http)).toBe(before);

    await userEvent.click(screen.getByRole('switch', { name: 'Refresh every 3 seconds' }));
    await vi.advanceTimersByTimeAsync(9000);
    expect(logGets(http)).toBe(before + 3);

    await userEvent.click(screen.getByRole('switch', { name: 'Refresh every 3 seconds' }));
    await vi.advanceTimersByTimeAsync(9000);
    expect(logGets(http)).toBe(before + 3);

    // Left on, then the page is left: no timer keeps reading.
    await userEvent.click(screen.getByRole('switch', { name: 'Refresh every 3 seconds' }));
    unmount();
    await vi.advanceTimersByTimeAsync(9000);
    expect(logGets(http)).toBe(before + 3);
  });

  it('reads on the timer only while the Hub answers and the page is in view', async () => {
    const http = fakeHub();
    const { rerender } = render(LogsSection, { http, level: 1, connected: false, refreshMs: 3000 });
    await waitFor(() => expect(logGets(http)).toBe(1));
    await userEvent.click(screen.getByRole('switch', { name: 'Refresh every 3 seconds' }));
    await vi.advanceTimersByTimeAsync(9000);
    expect(logGets(http)).toBe(1);

    const hidden = vi.spyOn(document, 'hidden', 'get').mockReturnValue(true);
    await rerender({ connected: true });
    await vi.advanceTimersByTimeAsync(9000);
    expect(logGets(http)).toBe(1);
    hidden.mockRestore();
    await vi.advanceTimersByTimeAsync(3000);
    expect(logGets(http)).toBe(2);
  });

  it('keeps a reader where they scrolled to, and follows the end otherwise', async () => {
    const http = fakeHub();
    render(LogsSection, { http, level: 1 });
    const log = screen.getByRole('region', { name: 'Log text' });
    await waitFor(() => expect(log).toHaveTextContent('daemon line'));
    let top = 0;
    Object.defineProperties(log, {
      scrollHeight: { get: () => 1000 },
      clientHeight: { get: () => 200 },
      scrollTop: { get: () => top, set: (value: number) => (top = value) },
    });

    top = 300; // reading higher up
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    await waitFor(() => expect(logGets(http)).toBe(2));
    await vi.advanceTimersByTimeAsync(0);
    expect(top).toBe(300);

    top = 800; // at the end
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    await waitFor(() => expect(logGets(http)).toBe(3));
    await vi.advanceTimersByTimeAsync(0);
    expect(top).toBe(1000);

    top = 300; // reading higher up, then another log: it opens at its end
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Log' }), 'rf');
    await waitFor(() => expect(log).toHaveTextContent('rf line'));
    await vi.advanceTimersByTimeAsync(0);
    expect(top).toBe(1000);
  });

  it('keeps the newer source when an older answer comes last', async () => {
    const http = fakeHub();
    let answerDaemon!: (logs: HubLogs) => void;
    http.get.mockImplementationOnce(
      () => new Promise<HubLogs>((resolve) => (answerDaemon = resolve)),
    );
    render(LogsSection, { http, level: 1 });
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Log' }), 'system');
    const log = screen.getByRole('region', { name: 'Log text' });
    await waitFor(() => expect(log).toHaveTextContent('system line'));
    answerDaemon({ ok: true, source: 'daemon', logs: 'stale daemon line' });
    await vi.advanceTimersByTimeAsync(0);
    expect(log).toHaveTextContent('system line');
  });

  it('offers the log detail only once the Hub has said its level', async () => {
    const { rerender } = render(LogsSection, { http: fakeHub(), level: null });
    expect(screen.queryByRole('radio', { name: /^Default/ })).toBeNull();

    await rerender({ level: 1 });
    expect(screen.getByRole('radio', { name: /^Default/ })).toBeChecked();
  });

  it('changes the log detail and says when the RF receiver takes it later', async () => {
    const http = fakeHub();
    render(LogsSection, { http, level: 1 });
    await userEvent.click(screen.getByRole('radio', { name: /^Debug/ }));
    expect(http.post).toHaveBeenCalledWith('/api/system-action', {
      action: 'log_level',
      logLevel: 3,
    });
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe(
        'Log detail saved: the RF receiver takes it at its next start.',
      ),
    );
    expect(screen.getByRole('radio', { name: /^Debug/ })).toBeChecked();
  });

  it('goes back to the level the Hub last accepted when it refuses a later change', async () => {
    const http = fakeHub();
    render(LogsSection, { http, level: 1 });
    await userEvent.click(screen.getByRole('radio', { name: /^Debug/ }));
    await waitFor(() => expect(appSnackbar().current?.message).toMatch(/^Log detail saved/));
    http.post.mockRejectedValueOnce(new HubError('http', 'denied', { status: 403 }));
    await userEvent.click(screen.getByRole('radio', { name: /^Developer/ }));
    await waitFor(() => expect(http.post).toHaveBeenCalledTimes(2));
    await waitFor(() => expect(screen.getByRole('radio', { name: /^Debug/ })).toBeChecked());
  });

  it('goes back to the Hub’s level when it refuses the change', async () => {
    const http = fakeHub();
    http.post.mockRejectedValueOnce(new HubError('http', 'denied', { status: 403 }));
    render(LogsSection, { http, level: 1 });
    await userEvent.click(screen.getByRole('radio', { name: /^Developer/ }));
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('The Hub did not change the log detail: denied'),
    );
    expect(screen.getByRole('radio', { name: /^Default/ })).toBeChecked();
  });
});

describe('RevertSection', () => {
  it('says how to go back from Linux 6.18', () => {
    render(RevertSection, { http: fakeHub(), available: false });
    expect(screen.getByRole('button', { name: 'Revert' })).toBeDisabled();
    expect(
      screen.getByText(
        'Not available on the Linux 6.18 system: go back with tools/rollback_kernel6.py over SSH.',
      ),
    ).toBeInTheDocument();
  });

  it('reverts after the warning and the typed word', async () => {
    const http = fakeHub();
    render(RevertSection, { http, available: true });
    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog', { name: 'Revert to the stock firmware?' })).getByRole(
        'button',
        { name: 'Continue' },
      ),
    );
    const confirm = screen.getByRole('alertdialog', { name: 'Type RESET to revert' });
    const revert = within(confirm).getByRole('button', { name: 'Revert now' });
    expect(revert).toBeDisabled();
    await userEvent.type(within(confirm).getByRole('textbox', { name: 'Type RESET' }), 'RESE');
    expect(revert).toBeDisabled();
    await userEvent.type(within(confirm).getByRole('textbox', { name: 'Type RESET' }), 'T');
    await userEvent.click(revert);
    expect(http.post).toHaveBeenCalledWith('/api/system-action', {
      action: 'factory_reset',
      confirm: 'RESET',
    });
    expect(
      screen.getByRole('alertdialog', { name: 'Reverting to the stock firmware' }),
    ).toBeInTheDocument();
  });

  it('shows the Hub’s refusal on the row', async () => {
    const http = fakeHub();
    http.post.mockRejectedValueOnce(
      new HubError('http', 'Not supported on this kernel', { status: 409 }),
    );
    render(RevertSection, { http, available: true });
    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Continue' }),
    );
    await userEvent.type(screen.getByRole('textbox', { name: 'Type RESET' }), 'reset');
    await userEvent.click(screen.getByRole('button', { name: 'Revert now' }));
    expect(await screen.findByText('Not supported on this kernel')).toBeInTheDocument();
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });

  it('keeps the question open while the Hub receives the revert', async () => {
    const http = fakeHub();
    let accept!: (value: unknown) => void;
    http.post.mockImplementationOnce(() => new Promise((resolve) => (accept = resolve)));
    render(RevertSection, { http, available: true });
    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Continue' }),
    );
    await userEvent.type(screen.getByRole('textbox', { name: 'Type RESET' }), 'RESET');
    await userEvent.click(screen.getByRole('button', { name: 'Revert now' }));
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(screen.getByRole('alertdialog', { name: 'Type RESET to revert' })).toBeInTheDocument();

    accept({ ok: true });
    expect(
      await screen.findByRole('alertdialog', { name: 'Reverting to the stock firmware' }),
    ).toBeInTheDocument();
  });

  it('shows the progress only once the Hub accepted, and announces a lost answer', async () => {
    const http = fakeHub();
    let fail!: (error: unknown) => void;
    http.post.mockImplementationOnce(() => new Promise((_, reject) => (fail = reject)));
    render(RevertSection, { http, available: true });
    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Continue' }),
    );
    await userEvent.type(screen.getByRole('textbox', { name: 'Type RESET' }), 'RESET');
    await userEvent.click(screen.getByRole('button', { name: 'Revert now' }));
    expect(
      screen.queryByRole('alertdialog', { name: 'Reverting to the stock firmware' }),
    ).toBeNull();
    expect(screen.getByRole('button', { name: 'Revert now' })).toBeDisabled();

    fail(new HubError('network', 'The Hub did not answer'));
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe(
        'The Hub did not revert to the stock firmware: The Hub did not answer',
      ),
    );
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });
});

describe('SystemScreen on generic Linux', () => {
  it('hides USB storage, kernel packages, stock revert, and absent zram/IR/RF controls', async () => {
    const linuxInfo: SystemInfo = {
      ...info,
      platform: 'linux',
      zram_available: false,
      swap_total_kb: 0,
      swap_used_kb: 0,
      swap_free_kb: 0,
      capabilities: { ir_tx: false, ir_rx: true, rf: false, bt: true },
    };
    const http = fakeHub({ '/api/system-info': linuxInfo });
    render(SystemScreen, {
      http,
      hub: {
        activityState: {
          type: 'activity_state',
          state: 0,
          activity: '-1',
          busy: false,
          sending: false,
          queued: '',
        },
        connection: 'connected',
        snapshot: { hub: { ir_outputs: 7 } } as never,
      },
      inventory: { devices: inventoryFixture.devices, follow: () => () => undefined },
    });

    await screen.findByText('6.18.65-harmony');
    expect(screen.queryByText('USB storage')).toBeNull();
    expect(screen.queryByText('Revert to the stock firmware')).toBeNull();
    expect(screen.queryByText('zram')).toBeNull();
    expect(screen.queryByText('IR outputs')).toBeNull();
    expect(screen.queryByRole('heading', { name: 'Drivers' })).toBeNull();
    expect(await screen.findByText('Bluetooth')).toBeInTheDocument();
    expect(screen.queryByText('Harmony RF')).toBeNull();
  });

  it('hides the entire Services section when both RF and BT are absent', () => {
    const http = fakeHub();
    render(ServicesSection, { http, showRf: false, showBt: false });
    expect(screen.queryByText('Services')).toBeNull();
  });
});
