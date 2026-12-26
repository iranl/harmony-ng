import { readFile } from 'node:fs/promises';
import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';

const TOKEN = 'hht_e2e';
const REPO = 'https://example.com/plugins/repository.json';
const RECEIVER_URL = 'https://example.com/plugins/demo-receiver-2.0.0.tar.gz';

interface Plugin {
  id: string;
  name: string;
  version: string;
  enabled: boolean;
  running: boolean;
  stopped: boolean;
  restarts: number;
  compatible: boolean;
  pid?: number;
  description?: string;
}

const plugin = (id: string, name: string, version = '1.0.0'): Plugin => ({
  id,
  name,
  version,
  enabled: true,
  running: true,
  stopped: false,
  restarts: 0,
  compatible: true,
  pid: 100,
});

/** The Hub's full backup without its passwords and keys (docs/API.md 9.1). */
function withoutSecrets(bundle: Record<string, unknown>) {
  const { wifi, auth, ...rest } = bundle;
  void wifi;
  void auth;
  return { ...rest, secrets_left_out: [{ section: 'wifi' }, { section: 'users' }] };
}

/**
 * A Hub with sign-in on and an admin signed in (the token is in the app storage), whose plugin
 * and backup routes keep their state as the Hub does. `vite preview` has no Hub, so these routes
 * answer as one. A restore of the accounts ends the session, as on the Hub (docs/API.md 9.2).
 */
async function fakeHub(page: Page) {
  const hub = {
    plugins: [plugin('demo-tv', 'Demo TV', '1.2.0')],
    repositories: [REPO],
    bundle: {
      version: 1,
      timestamp: 1,
      devices: { devices: [{ id: '101', name: 'Test TV' }] },
      activities: { activities: [{ id: '1', name: 'Watch TV' }] },
      settings: { hub_name: 'Test Hub' },
      mqtt: { enabled: false },
      wifi: 'network={\n  ssid="placeholder"\n}\n',
      auth: 'admin:placeholder-hash\n',
      hub_id: '20000101000000-000000',
    } as Record<string, unknown>,
    sessionValid: true,
    marketplaceReads: 0,
    installs: [] as Record<string, unknown>[],
    imports: [] as Record<string, unknown>[],
    sockets: [] as WebSocketRoute[],
  };

  await page.addInitScript(
    (token) => localStorage.setItem('harmony-ng.session.token', token),
    TOKEN,
  );
  await page.routeWebSocket('**/ws', (ws) => void hub.sockets.push(ws));
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  // Every other Hub route needs the session; the sign-in route gives a new one.
  await page.route(/\/(api|export|import)/, async (route) => {
    const request = route.request();
    const path = new URL(request.url()).pathname;
    if (path === '/api/auth/token') {
      hub.sessionValid = true;
      return route.fulfill({
        json: {
          ok: true,
          access_token: TOKEN,
          token_type: 'Bearer',
          expires_in: 86400,
          username: 'admin',
          role: 'admin',
        },
      });
    }
    if (!hub.sessionValid || request.headers().authorization !== `Bearer ${TOKEN}`) {
      return route.fulfill({ status: 401, json: { ok: false, error: 'Unauthorized' } });
    }
    const body = (request.method() === 'POST' ? request.postDataJSON() : {}) as Record<
      string,
      never
    >;
    const answer = (json: unknown, status = 200) => route.fulfill({ status, json });
    const find = () => hub.plugins.find((item) => item.id === body.id)!;

    switch (path) {
      case '/api/auth/me':
        return answer({
          ok: true,
          auth_enabled: true,
          authenticated: true,
          username: 'admin',
          role: 'admin',
        });
      case '/api/plugins': {
        const storage = { total_bytes: 100, used_bytes: 40, free_bytes: 60 };
        return answer({
          ok: true,
          plugins: hub.plugins,
          storage: {
            ...storage,
            total_formatted: '10 MB',
            used_formatted: '4 MB',
            free_formatted: '6 MB',
          },
        });
      }
      case '/api/plugins/action': {
        const target = find();
        if (body.action === 'stop') Object.assign(target, { running: false, stopped: true });
        if (body.action === 'start' || body.action === 'restart')
          Object.assign(target, { running: true, stopped: false });
        if (body.action === 'disable') Object.assign(target, { enabled: false, running: false });
        if (body.action === 'enable') Object.assign(target, { enabled: true });
        return answer({ ok: true, id: body.id, action: body.action, running: target.running });
      }
      case '/api/plugins/uninstall':
        hub.plugins = hub.plugins.filter((item) => item.id !== body.id);
        return answer({ ok: true, id: body.id, message: 'Plugin uninstalled' });
      case '/api/plugins/marketplace':
        hub.marketplaceReads += 1;
        return answer({
          ok: true,
          marketplace: [
            {
              id: 'demo-receiver',
              name: 'Demo Receiver',
              version: '2.0.0',
              repository: REPO,
              download_url: RECEIVER_URL,
              sha256: 'b'.repeat(64),
              compatible: true,
            },
          ],
        });
      case '/api/plugins/repositories':
        if (request.method() === 'POST') {
          hub.repositories =
            body.action === 'add'
              ? [...hub.repositories, body.url]
              : hub.repositories.filter((url) => url !== body.url);
        }
        return answer({ ok: true, repositories: hub.repositories });
      case '/api/plugins/install':
        hub.installs.push(body);
        // This Hub has no route to the download host: the browser has to fetch the archive.
        if (body.url === RECEIVER_URL) return answer({ ok: false, error: 'Download failed' }, 502);
        hub.plugins.push(
          body.sha256
            ? plugin('demo-receiver', 'Demo Receiver', '2.0.0')
            : plugin(body.url ? 'demo-dev' : 'demo-local', body.url ? 'Demo Dev' : 'Demo Local'),
        );
        return answer({ ok: true, message: 'Plugin installed successfully' });
      case '/export/bundle':
        return answer(
          new URL(request.url()).searchParams.get('secrets') === '1'
            ? hub.bundle
            : withoutSecrets(hub.bundle),
        );
      case '/export/auth':
        return route.fulfill({ body: hub.bundle.auth as string, contentType: 'text/plain' });
      case '/import': {
        hub.imports.push(body);
        if (body.target === 'bundle') {
          const payload = body.payload as Record<string, unknown>;
          const { wifi, network, secrets_left_out, ...rest } = payload;
          hub.bundle = { ...hub.bundle, ...(body.restore_network ? payload : rest) };
          void wifi;
          void network;
          void secrets_left_out;
        } else {
          hub.bundle[body.target] = body.payload;
        }
        if (body.target === 'bundle' || body.target === 'auth') hub.sessionValid = false;
        const leftOut = (body.payload as Record<string, unknown>).secrets_left_out;
        return answer({
          ok: true,
          message: 'Restored successfully',
          ...(leftOut ? { secrets: { kept: leftOut, missing: [], removed: [] } } : {}),
        });
      }
      default:
        return answer({ ok: false, error: 'not found' }, 404);
    }
  });
  // The plugin host allows cross-origin reads, as raw.githubusercontent.com does.
  await page.route(RECEIVER_URL, (route) =>
    route.fulfill({
      body: Buffer.from([1, 2, 3]),
      headers: { 'access-control-allow-origin': '*' },
    }),
  );
  return hub;
}

test('the line for a search with no match takes no room while there are matches', async ({
  page,
}) => {
  await fakeHub(page);
  await page.goto('/#/settings/plugins');
  for (const [tab, name] of [
    ['Installed', 'Demo TV'],
    ['Marketplace', 'Demo Receiver'],
  ]) {
    await page.getByRole('tab', { name: tab }).click();
    const card = page.getByRole('article', { name });
    const line = page.getByRole('tabpanel').locator('p[role="status"]');
    await expect(card).toBeVisible();
    await expect(line).toBeEmpty();
    // Both measures in one call: this Hub sends no snapshot, so the connection banner pushes the
    // page down after 2 s, which could fall between two calls.
    const [top, topWithoutLine] = await line.evaluate(
      (element, cardElement) => {
        const cardTop = () => cardElement!.getBoundingClientRect().top;
        const before = cardTop();
        element.style.display = 'none';
        const after = cardTop();
        element.style.display = '';
        return [before, after];
      },
      await card.elementHandle(),
    );
    expect(topWithoutLine).toBe(top);
    await page.getByLabel('Search plugins').fill('no such plugin');
    await expect(page.getByText('No matching plugins')).toBeVisible();
    await page.getByLabel('Search plugins').fill('');
  }
});

test('the switches and the buttons of the plugin cards in one row line up', async ({ page }) => {
  const hub = await fakeHub(page);
  hub.plugins.push({
    ...plugin('demo-tall', 'Demo Plugin With A Name That Takes More Than One Line (v2)'),
    description: 'A description that takes many more lines than the other one. '.repeat(5),
  });
  await page.setViewportSize({ width: 1280, height: 900 });
  await page.goto('/#/settings/plugins');

  const cards = page.getByRole('tabpanel').getByRole('article');
  await expect(cards).toHaveCount(2);
  // All measures in one call: the connection banner can push the page down between two calls.
  const [first, second] = await cards.evaluateAll((elements) =>
    elements.map((card) =>
      [card, card.querySelector('[role="switch"]')!, card.querySelector('button:not([role])')!].map(
        (element) => Math.round(element.getBoundingClientRect().top),
      ),
    ),
  );
  expect(second).toEqual(first);
});

test('runs a plugin lifecycle, installs from the marketplace and by hand, and edits repositories', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/plugins');

  const tv = page.getByRole('article', { name: 'Demo TV' });
  await expect(tv).toContainText('Running · PID 100');
  await tv.getByRole('button', { name: 'Stop' }).click();
  await expect(tv).toContainText('Stopped');
  await tv.getByRole('button', { name: 'Start Demo TV', exact: true }).click();
  await expect(tv).toContainText('Running');
  // Nothing went to the internet for a screen that did not ask for the marketplace.
  expect(hub.marketplaceReads).toBe(0);

  // The Hub cannot reach the download host: the browser downloads and uploads it with its checksum.
  await page.getByRole('tab', { name: 'Marketplace' }).click();
  await page
    .getByRole('article', { name: 'Demo Receiver' })
    .getByRole('button', { name: 'Install' })
    .click();
  await expect(page.getByRole('tab', { name: 'Installed', selected: true })).toBeVisible();
  await expect(page.getByRole('article', { name: 'Demo Receiver' })).toContainText('Running');
  expect(hub.installs).toEqual([
    { url: RECEIVER_URL, sha256: 'b'.repeat(64) },
    { archive_base64: 'AQID', sha256: 'b'.repeat(64) },
  ]);

  await page.getByRole('button', { name: /Development plugin from a URL/ }).click();
  await page.getByLabel('Plugin address').fill('https://example.com/raw/demo-dev');
  await page.getByRole('dialog').getByRole('button', { name: 'Install' }).click();
  await expect(page.getByRole('article', { name: 'Demo Dev' })).toBeVisible();

  await page.getByLabel('Upload an archive').setInputFiles({
    name: 'demo-local.tar.gz',
    mimeType: 'application/gzip',
    buffer: Buffer.from([1, 2, 3]),
  });
  await expect(page.getByRole('article', { name: 'Demo Local' })).toBeVisible();

  await tv.getByRole('button', { name: 'Uninstall' }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Uninstall' }).click();
  await expect(tv).toHaveCount(0);

  await page.getByRole('tab', { name: 'Repositories' }).click();
  await page.getByLabel('Repository address').fill('https://example.com/other/repository.json');
  await page.getByRole('button', { name: 'Add repository' }).click();
  await expect(page.getByText('https://example.com/other/repository.json')).toBeVisible();
  await page.getByRole('button', { name: `Remove ${REPO}` }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Delete' }).click();
  await expect(page.getByText(REPO, { exact: true })).toHaveCount(0);
  expect(hub.repositories).toEqual(['https://example.com/other/repository.json']);
});

test('downloads the full backup and restores it, the network only when asked', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/backup');

  await page.getByRole('switch', { name: 'Include passwords and keys' }).click();
  await expect(page.getByText(/never share it/)).toBeVisible();
  const downloading = page.waitForEvent('download');
  await page.getByRole('button', { name: /Full backup/ }).click();
  const download = await downloading;
  expect(download.suggestedFilename()).toBe('harmony_backup_bundle_with_passwords.json');
  const file = await readFile(await download.path());

  hub.bundle.settings = { hub_name: 'Changed since' };
  await page.getByLabel('Choose a file').setInputFiles({
    name: 'harmony_backup_bundle.json',
    mimeType: 'application/json',
    buffer: file,
  });
  await expect(page.getByText(/Ready to restore: Devices \(1\)/)).toBeVisible();
  await page.getByRole('button', { name: 'Restore', exact: true }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Restore' }).click();

  // The restore of a full backup ends the session: once signed in again, the comparison runs.
  await page.getByLabel('User name').fill('admin');
  await page.getByLabel('Password', { exact: true }).fill('secret');
  await page.getByRole('button', { name: 'Sign in' }).click();
  await expect(page.getByText('Restored: the Hub stores what the file holds.')).toBeVisible();
  await expect(page.getByText('Left as they were: Wi-Fi')).toBeVisible();
  expect(hub.imports[0]).toMatchObject({ target: 'bundle', restore_network: false });
  expect(hub.bundle.settings).toEqual({ hub_name: 'Test Hub' });

  // The sign-in replaced the page: the file is chosen again.
  await page.getByRole('button', { name: 'Close' }).click();
  await page.getByLabel('Choose a file').setInputFiles({
    name: 'harmony_backup_bundle.json',
    mimeType: 'application/json',
    buffer: file,
  });
  await page.getByRole('switch', { name: 'Restore Wi-Fi and Ethernet too' }).click();
  await expect(page.getByText(/The Hub may leave the network/)).toBeVisible();
  await page.getByRole('button', { name: 'Restore', exact: true }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Restore' }).click();
  await page.getByLabel('Password', { exact: true }).fill('secret');
  await page.getByLabel('User name').fill('admin');
  await page.getByRole('button', { name: 'Sign in' }).click();
  await expect(page.getByText('Restored: the Hub stores what the file holds.')).toBeVisible();
  expect(hub.imports[1]).toMatchObject({ target: 'bundle', restore_network: true });
});

test('downloads the full backup without its passwords, which a restore keeps', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/backup');

  const downloading = page.waitForEvent('download');
  await page.getByRole('button', { name: /Full backup/ }).click();
  const download = await downloading;
  expect(download.suggestedFilename()).toBe('harmony_backup_bundle.json');
  const file = await readFile(await download.path());
  expect(JSON.parse(file.toString())).not.toHaveProperty('wifi');

  await page.getByLabel('Choose a file').setInputFiles({
    name: 'harmony_backup_bundle.json',
    mimeType: 'application/json',
    buffer: file,
  });
  await expect(page.getByText(/^Not in the file: .* Wi-Fi, /)).toBeVisible();
  await page.getByRole('button', { name: 'Restore', exact: true }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Restore' }).click();
  await page.getByLabel('User name').fill('admin');
  await page.getByLabel('Password', { exact: true }).fill('secret');
  await page.getByRole('button', { name: 'Sign in' }).click();
  await expect(page.getByText(/^The Hub kept its own passwords and keys: Wi-Fi, /)).toBeVisible();
  await expect(page.getByText('Restored: the Hub stores what the file holds.')).toBeVisible();
  expect(hub.bundle.wifi).toContain('placeholder');
});
