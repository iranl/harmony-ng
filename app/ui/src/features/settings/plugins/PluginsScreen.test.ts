import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { marketplaceFixture, pluginsFixture } from '../../../test/fixtures/plugins';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { HubError } from '../../../lib/services/http';
import type { MarketplacePlugin, PluginList } from '../../../lib/services/types';
import type { SessionStatus } from '../../../lib/services/session.svelte';
import PluginsScreen from './PluginsScreen.svelte';

/** What the Hub answers, or how it fails to. */
type Answer<T> = T | (() => Promise<T>);
const read = <T>(answer: Answer<T>) =>
  typeof answer === 'function' ? (answer as () => Promise<T>)() : answer;
const fails = () => Promise.reject(new HubError('http', 'no route', { status: 502 }));
const searchField = () => screen.queryByRole('searchbox', { name: 'Search plugins' });
const oneColumnToggle = () => screen.queryByRole('button', { name: 'One column' });

type Post = (path: string, body: Record<string, unknown>) => Promise<unknown>;

function renderScreen({
  status = 'signed-in',
  post,
  plugins = pluginsFixture,
  marketplace = marketplaceFixture,
}: {
  status?: SessionStatus;
  post?: Post;
  plugins?: Answer<PluginList>;
  marketplace?: Answer<readonly MarketplacePlugin[]>;
} = {}) {
  const http = mockHubHttp(
    async (path: string) => {
      if (path === '/api/plugins') return read(plugins);
      if (path.startsWith('/api/plugins/marketplace')) {
        return { ok: true, marketplace: await read(marketplace) };
      }
      if (path === '/api/plugins/repositories') {
        return { ok: true, repositories: ['https://example.com/plugins/repository.json'] };
      }
      throw new Error(`unexpected GET ${path}`);
    },
    post ??
      (async () => ({
        ok: true,
        repositories: ['https://example.com/plugins/repository.json'],
      })),
  );
  render(PluginsScreen, { http, hub: { resyncCount: 0 }, session: { status } });
  return http;
}

const gets = (http: ReturnType<typeof renderScreen>) => http.get.mock.calls.map((call) => call[0]);
const posts = (http: ReturnType<typeof renderScreen>) =>
  http.post.mock.calls.map((call) => [call[0], call[1]]);

describe('PluginsScreen, installed', () => {
  it('shows the storage and each plugin with its state, without reading the marketplace', async () => {
    const http = renderScreen();

    expect(await screen.findByRole('article', { name: 'Demo TV' })).toHaveTextContent(
      'Running · PID 4242',
    );
    expect(screen.getByRole('article', { name: 'Demo Wake' })).toHaveTextContent('Stopped');
    expect(screen.getByRole('article', { name: 'Demo Old' })).toHaveTextContent('Needs an update');
    expect(screen.getByRole('progressbar', { name: '5.7 MB used of 9.5 MB' })).toBeInTheDocument();
    expect(gets(http)).toEqual(['/api/plugins']);
  });

  it('searches the cards as they are typed, reads nothing again and says when none match', async () => {
    const http = renderScreen();
    await screen.findByRole('article', { name: 'Demo TV' });
    const search = screen.getByRole('searchbox', { name: 'Search plugins' });
    await userEvent.type(search, 'wake');
    expect(screen.getAllByRole('article')).toHaveLength(1);
    expect(screen.queryByText('No matching plugins')).toBeNull();
    await userEvent.type(search, ' projector');
    expect(screen.queryByRole('article')).toBeNull();
    expect(screen.getByText('No matching plugins')).toHaveAttribute('role', 'status');
    await userEvent.clear(search);
    expect(screen.getAllByRole('article')).toHaveLength(3);
    expect(gets(http)).toEqual(['/api/plugins']);
  });

  it('shows the cards in one column when asked, on both lists', async () => {
    renderScreen();
    const card = await screen.findByRole('article', { name: 'Demo TV' });
    const toggle = screen.getByRole('button', { name: 'One column' });
    expect(toggle).toHaveAttribute('aria-pressed', 'false');
    await userEvent.click(toggle);
    expect(toggle).toHaveAttribute('aria-pressed', 'true');
    expect(card.parentElement).toHaveClass('one-column');
    await userEvent.click(screen.getByRole('tab', { name: 'Marketplace' }));
    const entry = await screen.findByRole('article', { name: 'Demo Receiver' });
    expect(entry.parentElement).toHaveClass('one-column');
  });

  it('offers no search or one-column view without a list to use them on', async () => {
    let answer: (list: PluginList) => void = () => {};
    renderScreen({ plugins: () => new Promise((resolve) => (answer = resolve)) });
    expect(searchField()).toBeNull();
    expect(oneColumnToggle()).toBeNull();
    answer({ ...pluginsFixture, plugins: [] });
    expect(await screen.findByText('No plugin installed')).toBeVisible();
    expect(searchField()).toBeNull();
    expect(oneColumnToggle()).toBeNull();
  });

  it('offers no search while the list could not be read', async () => {
    const answers = [async () => pluginsFixture, fails];
    renderScreen({ plugins: () => answers.shift()!() });
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    expect(searchField()).toBeVisible();
    await userEvent.click(within(tv).getByRole('button', { name: 'Stop Demo TV' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('could not be read');
    expect(searchField()).toBeNull();
    expect(oneColumnToggle()).toBeNull();
  });

  it('runs the lifecycle actions and reads the list again', async () => {
    const http = renderScreen();
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(within(tv).getByRole('button', { name: 'Stop Demo TV' }));
    const wake = screen.getByRole('article', { name: 'Demo Wake' });
    await userEvent.click(within(wake).getByRole('button', { name: 'Start Demo Wake' }));
    await userEvent.click(within(wake).getByRole('switch', { name: 'Enabled' }));
    await userEvent.click(within(tv).getByRole('button', { name: 'Pull files Demo TV' }));

    await waitFor(() =>
      expect(posts(http)).toEqual([
        ['/api/plugins/action', { id: 'demo-tv', action: 'stop' }],
        ['/api/plugins/action', { id: 'demo-wol', action: 'start' }],
        ['/api/plugins/action', { id: 'demo-wol', action: 'disable' }],
        ['/api/plugins/pull', { id: 'demo-tv' }],
      ]),
    );
    expect(gets(http).filter((path) => path === '/api/plugins')).toHaveLength(5);
  });

  it('uninstalls only once confirmed', async () => {
    const http = renderScreen();
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(within(tv).getByRole('button', { name: 'Uninstall Demo TV' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Uninstall Demo TV?' });
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(within(dialog).getByRole('button', { name: 'Uninstall' }));
    await waitFor(() =>
      expect(posts(http)).toEqual([['/api/plugins/uninstall', { id: 'demo-tv' }]]),
    );
  });

  it('adds a device of the plugin type from its card, and only from a plugin that has one', async () => {
    renderScreen();
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    expect(within(tv).getByRole('link', { name: 'Add device' })).toHaveAttribute(
      'href',
      '#/devices/new/plugin/demo-tv',
    );
    const wake = screen.getByRole('article', { name: 'Demo Wake' });
    expect(within(wake).queryByRole('link', { name: 'Add device' })).toBeNull();
  });

  it('pulls nothing and installs nothing while sign-in is off', async () => {
    renderScreen({ status: 'open' });
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    expect(within(tv).getByRole('button', { name: 'Pull files Demo TV' })).toBeDisabled();
    expect(screen.getByRole('button', { name: /Upload an archive/ })).toBeDisabled();
  });

  it('uploads a .tar.gz as a dev install and refuses other files', async () => {
    const http = renderScreen();
    await screen.findByRole('article', { name: 'Demo TV' });
    const input = screen.getByLabelText<HTMLInputElement>('Upload an archive', {
      selector: 'input',
    });

    await userEvent.upload(input, new File(['x'], 'demo.zip'), { applyAccept: false });
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.upload(input, new File([new Uint8Array([1, 2, 3])], 'demo.tar.gz'));
    await waitFor(() =>
      expect(posts(http)).toEqual([
        ['/api/plugins/install', { archive_base64: 'AQID', dev: true }],
      ]),
    );
  });

  it('installs a development plugin from a URL', async () => {
    const http = renderScreen();
    await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(screen.getByRole('button', { name: /Development plugin from a URL/ }));
    const sheet = screen.getByRole('dialog', { name: 'Development plugin from a URL' });
    const field = within(sheet).getByLabelText('Plugin address');

    await userEvent.type(field, 'not a url');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Install' }));
    expect(within(sheet).getByText(/Enter an http/)).toBeInTheDocument();

    await userEvent.clear(field);
    await userEvent.type(field, 'https://example.com/raw/demo');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Install' }));
    await waitFor(() =>
      expect(posts(http)).toEqual([
        ['/api/plugins/install', { url: 'https://example.com/raw/demo', dev: true }],
      ]),
    );
  });
});

describe('PluginsScreen, marketplace', () => {
  afterEach(() => vi.unstubAllGlobals());

  async function openMarketplace(options?: Parameters<typeof renderScreen>[0]) {
    const http = renderScreen(options);
    await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(screen.getByRole('tab', { name: 'Marketplace' }));
    await screen.findByRole('article', { name: 'Demo Receiver' });
    return http;
  }

  it('reads the catalog once opened and offers what each entry allows', async () => {
    const http = await openMarketplace();

    expect(gets(http)).toContain('/api/plugins/marketplace');
    const tv = screen.getByRole('article', { name: 'Demo TV' });
    // Plugins update from the Updates screen, after the Hub.
    expect(
      within(tv).getByRole('link', { name: 'Update to v1.3.0 in Updates Demo TV' }),
    ).toHaveAttribute('href', '#/settings/updates');
    expect(within(tv).getByRole('link', { name: 'Documentation' })).toHaveAttribute(
      'href',
      'https://example.com/plugins/demo-tv',
    );
    expect(
      within(screen.getByRole('article', { name: 'Demo Receiver' })).getByRole('button', {
        name: 'Install Demo Receiver',
      }),
    ).toBeEnabled();
    expect(screen.getByRole('article', { name: 'Demo Future' })).toHaveTextContent(
      'Needs Harmony-NG 9.0.0',
    );
    expect(screen.getByRole('article', { name: 'Demo Wake' })).toHaveTextContent('Installed');

    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(gets(http)).toContain('/api/plugins/marketplace?refresh=1');
  });

  it('searches the catalog, and says when none match', async () => {
    renderScreen();
    await userEvent.click(await screen.findByRole('tab', { name: 'Marketplace' }));
    await screen.findByRole('article', { name: 'Demo Receiver' });
    const search = screen.getByRole('searchbox', { name: 'Search plugins' });
    await userEvent.type(search, 'receiver');
    expect(screen.getAllByRole('article')).toHaveLength(1);
    await userEvent.type(search, ' x9');
    expect(screen.queryByRole('article')).toBeNull();
    expect(screen.getByText('No matching plugins')).toBeVisible();
  });

  it.each([
    ['loads', () => new Promise<never>(() => {}), 'Downloading the catalog…'],
    ['could not be read', fails, 'The catalog could not be downloaded: no route'],
    ['is empty', [], 'No plugin in the repositories. Check the Repositories tab.'],
  ])('offers no search while the catalog %s', async (_state, marketplace, text) => {
    renderScreen({ marketplace });
    await userEvent.click(await screen.findByRole('tab', { name: 'Marketplace' }));
    expect(await screen.findByText(text)).toBeVisible();
    expect(searchField()).toBeNull();
    expect(oneColumnToggle()).toBeNull();
  });

  it('installs, falls back to the browser download, and goes back to the installed list', async () => {
    const http = await openMarketplace({
      post: async (_path, body) => {
        if ('url' in body) throw new HubError('http', 'no route', { status: 502 });
        return { ok: true };
      },
    });
    vi.stubGlobal('fetch', async () => new Response(new Uint8Array([1, 2, 3])));
    const receiver = screen.getByRole('article', { name: 'Demo Receiver' });
    await userEvent.click(within(receiver).getByRole('button', { name: 'Install Demo Receiver' }));

    await waitFor(() =>
      expect(posts(http)).toEqual([
        [
          '/api/plugins/install',
          { url: marketplaceFixture[1].download_url, sha256: marketplaceFixture[1].sha256 },
        ],
        ['/api/plugins/install', { archive_base64: 'AQID', sha256: marketplaceFixture[1].sha256 }],
      ]),
    );
    expect(
      await screen.findByRole('tab', { name: 'Installed', selected: true }),
    ).toBeInTheDocument();
  });

  it('says why installs are off while sign-in is off', async () => {
    await openMarketplace({ status: 'open' });
    expect(await screen.findByText(/Turn sign-in on to install plugins/)).toBeInTheDocument();
    expect(
      within(screen.getByRole('article', { name: 'Demo Receiver' })).getByRole('button', {
        name: 'Install Demo Receiver',
      }),
    ).toBeDisabled();
  });

  it('warns only when a plugin needs more space and never blocks installs', async () => {
    await openMarketplace({
      plugins: {
        ...pluginsFixture,
        storage: { ...pluginsFixture.storage!, reserve_bytes: 256 * 1024 },
      },
      marketplace: [
        { ...marketplaceFixture[0], unpacked_bytes: 500_000 },
        { ...marketplaceFixture[1], unpacked_bytes: 3_800_000 },
        { ...marketplaceFixture[2], unpacked_bytes: 100_000 },
        { ...marketplaceFixture[3], unpacked_bytes: 100_000 },
      ],
    });

    const tv = screen.getByRole('article', { name: 'Demo TV' });
    expect(tv).not.toHaveTextContent('Needs more space');

    const receiver = screen.getByRole('article', { name: 'Demo Receiver' });
    expect(receiver).toHaveTextContent('Needs more space');
    expect(within(receiver).getByRole('button', { name: 'Install Demo Receiver' })).toBeEnabled();

    const future = screen.getByRole('article', { name: 'Demo Future' });
    expect(future).not.toHaveTextContent('Needs more space');

    const wake = screen.getByRole('article', { name: 'Demo Wake' });
    expect(wake).not.toHaveTextContent('Needs more space');
  });

  it('omits storage fit hints when unpacked_bytes, Hub storage, or reserve_bytes is absent', async () => {
    await openMarketplace({
      plugins: { ok: true, plugins: pluginsFixture.plugins },
      marketplace: [{ ...marketplaceFixture[1], unpacked_bytes: 500_000 }],
    });

    const receiver = screen.getByRole('article', { name: 'Demo Receiver' });
    expect(receiver).not.toHaveTextContent('Needs more space');
    expect(within(receiver).getByRole('button', { name: 'Install Demo Receiver' })).toBeEnabled();
  });
});

describe('PluginsScreen, repositories', () => {
  it('adds a repository by URL and removes one once confirmed', async () => {
    const http = renderScreen();
    await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(screen.getByRole('tab', { name: 'Repositories' }));
    const field = await screen.findByLabelText('Repository address');

    await userEvent.type(field, 'example.com/repository.json');
    await userEvent.click(screen.getByRole('button', { name: 'Add repository' }));
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.clear(field);
    await userEvent.type(field, 'https://example.com/other/repository.json');
    await userEvent.click(screen.getByRole('button', { name: 'Add repository' }));
    await userEvent.click(
      await screen.findByRole('button', {
        name: 'Remove https://example.com/plugins/repository.json',
      }),
    );
    expect(posts(http)).toHaveLength(1);
    await userEvent.click(
      within(screen.getByRole('alertdialog', { name: 'Remove this repository?' })).getByRole(
        'button',
        { name: 'Delete' },
      ),
    );

    await waitFor(() =>
      expect(posts(http)).toEqual([
        [
          '/api/plugins/repositories',
          { action: 'add', url: 'https://example.com/other/repository.json' },
        ],
        [
          '/api/plugins/repositories',
          { action: 'remove', url: 'https://example.com/plugins/repository.json' },
        ],
      ]),
    );
  });
});

describe('PluginsScreen, slow reads', () => {
  it('keeps the list a repository change gave when the first read answers last', async () => {
    const http = renderScreen();
    await screen.findByRole('article', { name: 'Demo TV' });
    const answer = http.get.getMockImplementation()!;
    let first: (value: unknown) => void = () => {};
    http.get.mockImplementation(async (path: string, ...rest: unknown[]) =>
      path === '/api/plugins/repositories'
        ? new Promise<never>((resolve) => (first = resolve as (value: unknown) => void))
        : answer(path, ...(rest as [])),
    );
    await userEvent.click(screen.getByRole('tab', { name: 'Repositories' }));
    await userEvent.type(
      await screen.findByLabelText('Repository address'),
      'https://example.com/other/repository.json',
    );
    await userEvent.click(screen.getByRole('button', { name: 'Add repository' }));
    await screen.findByRole('button', {
      name: 'Remove https://example.com/plugins/repository.json',
    });

    first({ ok: true, repositories: [] });
    await new Promise((resolve) => setTimeout(resolve, 0));
    expect(
      screen.getByRole('button', { name: 'Remove https://example.com/plugins/repository.json' }),
    ).toBeInTheDocument();
  });
});

describe('PluginsScreen, pairing', () => {
  it('pairs with the code the device shows', async () => {
    const http = renderScreen({
      post: async (_path, body) =>
        body.action === 'start'
          ? { ok: true, stage: 'pin_required' }
          : { ok: true, stage: 'done', message: 'Paired with the TV' },
    });
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(within(tv).getByRole('button', { name: 'Pair with TV Demo TV' }));
    const sheet = screen.getByRole('dialog', { name: 'Pair Demo TV' });

    await userEvent.click(within(sheet).getByRole('button', { name: 'Pair with TV' }));
    expect(within(sheet).getByRole('alert')).toHaveTextContent('Enter the address of the device.');
    await userEvent.type(within(sheet).getByLabelText('Device address'), '192.0.2.10');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Pair with TV' }));

    const code = await within(sheet).findByLabelText('Code');
    await userEvent.type(code, '12');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Verify code' }));
    expect(within(sheet).getByRole('alert')).toHaveTextContent('The code has 4 characters.');
    await userEvent.type(code, 'ab');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Verify code' }));

    expect(await within(sheet).findByText('Paired with the TV')).toBeInTheDocument();
    expect(posts(http)).toEqual([
      ['/api/plugins/pair', { id: 'demo-tv', action: 'start', host: '192.0.2.10' }],
      ['/api/plugins/pair', { id: 'demo-tv', action: 'pin', host: '192.0.2.10', pin: '12AB' }],
    ]);
  });

  it('shows the plugin message when it refuses the code', async () => {
    renderScreen({
      post: async (_path, body) => {
        if (body.action === 'start') return { ok: true, stage: 'pin_required' };
        throw new HubError('http', 'Wrong PIN', {
          status: 400,
          data: { ok: false, stage: 'error', message: 'Wrong PIN' },
        });
      },
    });
    const tv = await screen.findByRole('article', { name: 'Demo TV' });
    await userEvent.click(within(tv).getByRole('button', { name: 'Pair with TV Demo TV' }));
    const sheet = screen.getByRole('dialog', { name: 'Pair Demo TV' });
    await userEvent.type(within(sheet).getByLabelText('Device address'), '192.0.2.10');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Pair with TV' }));
    await userEvent.type(await within(sheet).findByLabelText('Code'), '1234');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Verify code' }));

    expect(await within(sheet).findByRole('alert')).toHaveTextContent('Pairing failed: Wrong PIN');
  });
});
