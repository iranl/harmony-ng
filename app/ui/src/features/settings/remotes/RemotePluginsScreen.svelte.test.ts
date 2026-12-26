import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../../../lib/services/http';
import type {
  RemoteCatalogEntry,
  RemotePluginProgress,
  RemotePluginsState,
} from '../../../lib/services/remote-plugins';
import type { SessionStatus } from '../../../lib/services/session.svelte';
import RemotePluginsScreen from './RemotePluginsScreen.svelte';

const SHA = 'a'.repeat(64);

function state(over: Partial<RemotePluginsState> = {}): RemotePluginsState {
  return {
    ok: true,
    slot: 1,
    remote: {
      found: true,
      active: true,
      plugin_api: 1,
      theme_api: 1,
      themes: true,
      apps: true,
    },
    installed: [
      { id: 'neon', type: 'theme', name: 'Neon', version: '1.0.0' },
      { id: 'snake', type: 'app', name: 'Snake', version: '1.0.0' },
    ],
    on_remote: [
      { id: 'neon', type: 'theme', version: '1.0.0', active: true, night: true },
      { id: 'snake', type: 'app', version: '1.0.0' },
    ],
    app: null,
    space: { data_free_kb: 32028, data_keep_kb: 4096, tmp_free_kb: 29356, tmp_need_kb: 5120 },
    ...over,
  };
}

const entry = (over: Partial<RemoteCatalogEntry>): RemoteCatalogEntry => ({
  id: 'aurora',
  type: 'theme',
  name: 'Aurora',
  version: '1.0.1',
  url: 'https://x.invalid/aurora.tar.gz',
  sha256: SHA,
  size: 40_000,
  permissions: [],
  repository: 'https://x.invalid/repository.json',
  verified: true,
  ...over,
});

function setup({
  info = state(),
  catalog = [entry({})] as RemoteCatalogEntry[],
  progress = [{ ok: true, state: 'idle' }] as RemotePluginProgress[],
  status = 'signed-in' as SessionStatus,
  refuse = null as HubError | null,
  installReply = { ok: true, status: 'started' } as unknown,
} = {}) {
  const posts: { path: string; body: Record<string, unknown> }[] = [];
  const http = {
    get: vi.fn(async (path: string) => {
      if (path.startsWith('/api/remote-plugins/catalog')) return { ok: true, plugins: catalog };
      if (path === '/api/remote-plugins/progress') {
        return progress.length > 1 ? progress.shift()! : progress[0]!;
      }
      if (path.startsWith('/api/remote-plugins?')) return info;
      throw new Error(`unexpected GET ${path}`);
    }),
    post: vi.fn(async (path: string, body: Record<string, unknown>) => {
      posts.push({ path, body });
      if (refuse) throw refuse;
      return path.endsWith('/install') ? installReply : { ok: true };
    }),
  };
  const snackbar = { show: vi.fn() };
  const { unmount } = render(RemotePluginsScreen, {
    props: {
      params: { slot: '1' },
      http: http as unknown as HubHttpClient,
      session: { status },
      snackbar,
    },
  });
  return { http, posts, snackbar, unmount };
}

const installedList = () => screen.findByRole('list', { name: 'On this remote' });
const marketList = () => screen.findByRole('list', { name: 'Marketplace' });

afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
});

describe('RemotePluginsScreen', () => {
  it('lists the themes on the remote with their state and the room left', async () => {
    const { http } = setup();
    const list = await installedList();
    expect(within(list).getByText('Neon')).toBeVisible();
    expect(within(list).getByText('Version 1.0.0 · In use · By night')).toBeVisible();
    expect(within(list).queryByText('Snake')).toBeNull();
    // 32028 KB free less 4096 KB kept free
    expect(screen.getByText('27.3 MB free on the remote for plugins')).toBeVisible();
    expect(http.get).toHaveBeenCalledWith('/api/remote-plugins?slot=1&live=1', expect.anything());
  });

  it('says why when the remote cannot take plugins', async () => {
    setup({
      info: state({ remote: { ...state().remote, themes: false, apps: false, theme_api: 0 } }),
    });
    expect(await screen.findByText(/need a remote on the Linux 6\.18 system/)).toBeVisible();
  });

  it('leaves the room out for a remote that does not report it', async () => {
    setup({ info: state({ space: undefined }) });
    await installedList();
    expect(screen.queryByText(/MB free on the remote/)).toBeNull();
  });

  it('sets a theme for the night and removes one after asking', async () => {
    const { posts } = setup();
    const list = await installedList();
    await userEvent.click(within(list).getByRole('button', { name: 'Use by night Neon' }));
    await waitFor(() =>
      expect(posts).toContainEqual({
        path: '/api/remote-plugins/theme',
        body: { slot: 1, id: 'neon', for: 'night' },
      }),
    );
    await userEvent.click(within(list).getByRole('button', { name: 'Remove Neon' }));
    const dialog = await screen.findByRole('alertdialog');
    expect(within(dialog).getByText('Remove Neon from this remote?')).toBeVisible();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Remove' }));
    await waitFor(() =>
      expect(posts).toContainEqual({
        path: '/api/remote-plugins/remove',
        body: { slot: 1, id: 'neon' },
      }),
    );
  });

  it('shows the remote not answering as a failure', async () => {
    const { snackbar } = setup({
      refuse: new HubError('http', 'The remote did not answer', { status: 503 }),
    });
    const list = await installedList();
    await userEvent.click(within(list).getByRole('button', { name: 'Use now Neon' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('The remote did not answer', expect.anything()),
    );
  });

  it('opens and stops an app', async () => {
    const { posts } = setup({ info: state({ app: { id: 'snake', state: 'running' } }) });
    await installedList();
    await userEvent.click(screen.getByRole('tab', { name: 'Apps' }));
    const list = await installedList();
    expect(within(list).getByText('Version 1.0.0 · Running')).toBeVisible();
    await userEvent.click(within(list).getByRole('button', { name: 'Stop Snake' }));
    await waitFor(() =>
      expect(posts).toContainEqual({ path: '/api/remote-plugins/stop', body: { slot: 1 } }),
    );
  });

  it('opens an app that is not running', async () => {
    const { posts } = setup();
    await installedList();
    await userEvent.click(screen.getByRole('tab', { name: 'Apps' }));
    await userEvent.click(
      within(await installedList()).getByRole('button', { name: 'Open on the remote Snake' }),
    );
    await waitFor(() =>
      expect(posts).toContainEqual({
        path: '/api/remote-plugins/launch',
        body: { slot: 1, id: 'snake' },
      }),
    );
  });

  it('asks to turn on sign-in before apps are installed', async () => {
    setup({ status: 'open', catalog: [entry({ id: 'doom', type: 'app', name: 'Doom' })] });
    await installedList();
    await userEvent.click(screen.getByRole('tab', { name: 'Apps' }));
    expect(
      await screen.findByText('Turn on sign-in on the Hub before installing apps.'),
    ).toBeVisible();
    await userEvent.click(screen.getByRole('button', { name: 'Browse the marketplace' }));
    const market = await marketList();
    expect(within(market).getByRole('button', { name: 'Install Doom' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Install from a file' })).toBeDisabled();
  });

  it('marks a marketplace entry the remote has no room for', async () => {
    setup({
      info: state({
        space: { data_free_kb: 4200, data_keep_kb: 4096, tmp_free_kb: 29356, tmp_need_kb: 5120 },
      }),
      catalog: [
        entry({}),
        entry({ id: 'huge', name: 'Huge', size: 500_000 }),
        entry({ id: 'other', name: 'Other', verified: false, size: undefined }),
      ],
    });
    await installedList();
    await userEvent.click(screen.getByRole('button', { name: 'Browse the marketplace' }));
    const market = await marketList();
    const rows = within(market).getAllByRole('listitem');
    const row = (name: string) => rows.find((r) => within(r).queryByText(name))!;
    expect(within(row('Huge')).getByText(/Not enough room on the remote/)).toBeVisible();
    expect(within(row('Huge')).getByRole('button', { name: 'Install Huge' })).toBeDisabled();
    expect(within(row('Aurora')).getByRole('button', { name: 'Install Aurora' })).toBeEnabled();
    // an unknown size may fit: the Hub and the remote check again
    expect(within(row('Other')).getByText(/Unverified repository/)).toBeVisible();
    expect(within(row('Other')).getByRole('button', { name: 'Install Other' })).toBeEnabled();
  });

  it('installs from the marketplace and follows the transfer to the end', async () => {
    const { posts, snackbar } = setup({
      progress: [
        { ok: true, state: 'idle' },
        { ok: true, state: 'sending', sent_bytes: 20_000, total_bytes: 40_000 },
        {
          ok: true,
          state: 'done',
          result: { state: 'done', id: 'aurora', name: 'Aurora', version: '1.0.1', slot: 1 },
        },
      ],
    });
    await installedList();
    await userEvent.click(screen.getByRole('button', { name: 'Browse the marketplace' }));
    await userEvent.click(
      within(await marketList()).getByRole('button', { name: 'Install Aurora' }),
    );
    expect(posts[0]).toEqual({
      path: '/api/remote-plugins/install',
      body: expect.objectContaining({ slot: 1, catalog_id: 'aurora' }),
    });
    await waitFor(() => expect(snackbar.show).toHaveBeenCalledWith('Aurora installed'), {
      timeout: 4000,
    });
  });

  it('stops following a transfer once it is left, with a poll on its way too', async () => {
    vi.useFakeTimers();
    const { http, unmount } = setup({ progress: [{ ok: true, slot: 1, state: 'sending' }] });
    const get = http.get.getMockImplementation()!;
    let polls = 0;
    http.get.mockImplementation(async (path) => {
      if (path === '/api/remote-plugins/progress') {
        polls += 1;
        await new Promise((resolve) => setTimeout(resolve, 200));
      }
      return get(path);
    });
    // The first read, its answer, and the poll a second later.
    await vi.advanceTimersByTimeAsync(1250);
    expect(polls).toBe(2);
    unmount();
    await vi.advanceTimersByTimeAsync(10_000);
    expect(polls).toBe(2);
  });

  it('shows an app’s permissions and installs it once they are allowed', async () => {
    const { posts } = setup({
      catalog: [entry({ id: 'bt-pair', type: 'app', name: 'Pair', permissions: ['bt.pair'] })],
      installReply: {
        ok: false,
        status: 'needs_acceptance',
        id: 'bt-pair',
        permissions: ['bt.pair', 'devices.read'],
        sensitive: ['bt.pair'],
      },
    });
    await installedList();
    await userEvent.click(screen.getByRole('tab', { name: 'Apps' }));
    await userEvent.click(screen.getByRole('button', { name: 'Browse the marketplace' }));
    await userEvent.click(within(await marketList()).getByRole('button', { name: 'Install Pair' }));
    const dialog = await screen.findByRole('dialog');
    expect(within(dialog).getByText('Allow bt-pair to use:')).toBeVisible();
    expect(within(dialog).getByText('bt.pair')).toBeVisible();
    expect(within(dialog).getByText('devices.read')).toBeVisible();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Allow and install' }));
    await waitFor(() => expect(posts).toHaveLength(2));
    expect(posts[1]!.body).toEqual(
      expect.objectContaining({ catalog_id: 'bt-pair', accept_permissions: true }),
    );
  });

  it('refuses a file the remote has no room for without sending it', async () => {
    const { posts, snackbar } = setup({
      info: state({
        space: { data_free_kb: 4200, data_keep_kb: 4096, tmp_free_kb: 29356, tmp_need_kb: 5120 },
      }),
    });
    await installedList();
    const input = document.querySelector<HTMLInputElement>('input[type="file"]')!;
    const file = new File([new Uint8Array(300_000)], 'big.tar.gz', { type: 'application/gzip' });
    await userEvent.upload(input, file);
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith(
        'Install failed: Not enough room on the remote',
        expect.anything(),
      ),
    );
    expect(posts).toHaveLength(0);
  });
});
