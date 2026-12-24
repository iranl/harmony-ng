import { expect, test, type Page } from '@playwright/test';
import { FakeHub } from './support/fake-hub.ts';

/** The subnet the scan asks when nothing tells it the network (hub-scan.svelte.ts). */
const SUBNET = 'http://192.168.1.*:8089';
const TEST_HUB = 'http://192.168.1.20:8089';

/**
 * The local network: a Hub at 192.168.1.20, nothing at the other addresses. `hold` keeps the
 * empty addresses from answering, as on a real network where they time out.
 */
async function network(page: Page, options: { hold?: boolean; hub?: FakeHub } = {}) {
  await page.route(`${SUBNET}/**`, async (route) => {
    if (options.hold) await new Promise(() => {});
    await route.abort('connectionrefused');
  });
  const hub = options.hub ?? new FakeHub({ authEnabled: false });
  await hub.install(page, TEST_HUB);
  return hub;
}

const stored = (page: Page, key: string) =>
  page.evaluate((name) => localStorage.getItem(`harmony-ng.${name}`), key);

test('adds a Hub with an app token, edits it, connects, and revokes the token on delete', async ({
  page,
}) => {
  await new FakeHub({ authEnabled: false }).install(page);
  const den = new FakeHub({ accounts: { bob: { password: 'pw', role: 'user' } } });
  await den.install(page, 'http://192.168.77.20:8089');
  await page.goto('/#/settings/hubs');

  await page.getByRole('button', { name: /Add a Hub/ }).click();
  const sheet = page.getByRole('dialog', { name: 'Add a Hub' });
  await sheet.getByLabel('Name', { exact: true }).fill('Den');
  await sheet.getByLabel('Address').fill('192.168.77.20');
  await sheet.getByLabel('User name').fill('bob');
  await sheet.getByLabel('Password', { exact: true }).fill('pw');
  await sheet.getByRole('button', { name: 'Test' }).click();
  await expect(sheet.getByRole('status')).toHaveText(
    'A Hub answers: version 4.0.0. The sign-in works.',
  );
  await sheet.getByRole('button', { name: 'Add' }).click();

  const list = page.getByRole('list', { name: 'Hubs' });
  await expect(list).toContainText('Den');
  const [token] = [...den.tokens.values()];
  expect(token).toMatchObject({ owner: 'bob', role: 'user', name: /^Harmony-NG app \(/ });
  expect(den.sessions.size).toBe(0);
  const kept = await page.evaluate(() => JSON.stringify({ ...localStorage }));
  expect(kept).toContain(token.secret);
  expect(kept).not.toContain('"pw"');

  await list.getByRole('button', { name: 'Options for Den' }).click();
  await page.getByRole('menuitem', { name: 'Edit' }).click();
  const edit = page.getByRole('dialog', { name: 'Edit Hub' });
  await edit.getByLabel('Name', { exact: true }).fill('Study');
  await edit.getByRole('button', { name: 'Save' }).click();
  await expect(list).toContainText('Study');

  await list.getByRole('button', { name: /^Study/ }).click();
  await expect(list.getByRole('listitem').filter({ hasText: 'Study' })).toContainText('Active');
  await expect.poll(() => den.requests).toContain('GET /api/auth/me');

  await list.getByRole('button', { name: 'Options for Study' }).click();
  await page.getByRole('menuitem', { name: 'Delete' }).click();
  await page
    .getByRole('alertdialog', { name: 'Delete Study?' })
    .getByRole('button', { name: 'Delete' })
    .click();

  await expect(list).not.toContainText('Study');
  expect(den.requests).toContain(`DELETE /api/auth/tokens?id=${token.id}`);
  expect(den.tokens.size).toBe(0);
  await expect(list.getByRole('listitem').filter({ hasText: 'This Hub' })).toContainText('Active');
  expect(await stored(page, 'hubs.saved')).toBe('[]');
});

test('finds a test Hub on the network and saves nothing until the user adds it', async ({
  page,
}) => {
  await new FakeHub({ authEnabled: false }).install(page);
  await network(page);
  await page.goto('/#/settings/hubs');

  await page.getByRole('button', { name: 'Search the network' }).click();

  const found = page.getByRole('list', { name: 'On this network' });
  await expect(found).toContainText('Test Hub');
  await expect(found).toContainText('192.168.1.20 · 4.0.0');
  await expect(page.getByRole('progressbar')).toHaveCount(0);
  expect(await stored(page, 'hubs.saved')).toBeNull();
});

test('cancels a search under way', async ({ page }) => {
  await new FakeHub({ authEnabled: false }).install(page);
  await network(page, { hold: true });
  await page.goto('/#/settings/hubs');

  await page.getByRole('button', { name: 'Search the network' }).click();
  await expect(page.getByRole('progressbar', { name: 'Search progress' })).toBeVisible();
  await page.getByRole('button', { name: 'Cancel' }).click();

  await expect(page.getByText('Search stopped.')).toBeVisible();
  await expect(page.getByRole('progressbar')).toHaveCount(0);
  await expect(page.getByRole('button', { name: 'Search again' })).toBeVisible();
});

test.describe('first run of a wrapped app', () => {
  test.beforeEach(async ({ page }) => {
    // What Tauri puts on its webview's window (services/platform.ts).
    await page.addInitScript(() => Object.assign(window, { __TAURI_INTERNALS__: {} }));
  });

  test('searches the network by itself, then connects to the Hub chosen', async ({ page }) => {
    const hub = await network(page);
    await page.goto('/');

    await expect(page.getByRole('heading', { name: 'Connect to your Hub' })).toBeVisible();
    await expect(page.getByRole('navigation')).toHaveCount(0);
    await page.getByRole('button', { name: 'Add Test Hub' }).click();
    await page
      .getByRole('dialog', { name: 'Add a Hub' })
      .getByRole('button', { name: 'Add' })
      .click();

    await expect(page.getByRole('heading', { name: 'Remote' })).toBeVisible();
    await expect.poll(() => hub.requests).toContain('GET /api/auth/me');
    expect(await stored(page, 'hubs.active')).toMatch(/^hub-/);

    await page.reload();
    await expect(page.getByRole('heading', { name: 'Remote' })).toBeVisible();
  });

  test('takes an address typed by hand when the search finds nothing', async ({ page }) => {
    await page.route(`${SUBNET}/**`, (route) => route.abort('connectionrefused'));
    const hub = new FakeHub({ authEnabled: false });
    await hub.install(page, 'http://10.9.8.7:8089');
    await page.goto('/');

    await expect(
      page.getByText('No Hub found. Check that it is on, or enter its address.'),
    ).toBeVisible();
    await page.getByRole('button', { name: 'Enter an address' }).click();
    const sheet = page.getByRole('dialog', { name: 'Add a Hub' });
    await sheet.getByLabel('Address').fill('10.9.8.7');
    await sheet.getByRole('button', { name: 'Add' }).click();

    await expect(page.getByRole('heading', { name: 'Remote' })).toBeVisible();
    await expect.poll(() => hub.requests).toContain('GET /api/auth/me');
  });
});

test.describe('several Hubs in a wrapped app', () => {
  const DEN = 'http://10.9.8.7:8089';
  const STUDY = 'http://10.9.8.8:8089';

  test.beforeEach(async ({ page }) => {
    await page.addInitScript(
      ([den, study]) => {
        Object.assign(window, { __TAURI_INTERNALS__: {} });
        if (localStorage.getItem('harmony-ng.hubs.saved')) return;
        const saved = [
          { id: 'hub-den', name: 'Den', url: den },
          { id: 'hub-study', name: 'Study', url: study },
        ];
        localStorage.setItem('harmony-ng.hubs.saved', JSON.stringify(saved));
        localStorage.setItem('harmony-ng.hubs.active', 'hub-den');
      },
      [DEN, STUDY],
    );
    await new FakeHub({ authEnabled: false }).install(page, DEN);
    // Den's one activity: what must not stay on screen once another Hub is chosen.
    await page.route(`${DEN}/api/activities`, (route) =>
      route.fulfill({
        json: {
          activities: [{ id: '1001', name: 'Watch TV', type: 'WatchTV', order: 1, deviceIds: [] }],
          currentId: '-1',
          state: 0,
        },
        headers: { 'Access-Control-Allow-Origin': '*' },
      }),
    );
  });

  for (const [where, width] of [
    ['the rail', 1200],
    ['the line under the title', 400],
  ] as const) {
    test(`switches Hubs from ${where}`, async ({ page }) => {
      const study = new FakeHub({ authEnabled: false });
      await study.install(page, STUDY);
      await page.setViewportSize({ width, height: 800 });
      await page.goto('/#/activities');
      await expect(page.getByRole('main')).toContainText('Watch TV');

      await page.getByRole('button', { name: /^Den/ }).click();
      await expect(page.getByRole('menuitemradio', { name: 'Den' })).toBeChecked();
      await page.getByRole('menuitemradio', { name: 'Study' }).click();

      await expect(page.getByText('Now using Study')).toBeVisible();
      await expect.poll(() => study.requests).toContain('GET /api/auth/me');
      expect(await stored(page, 'hubs.active')).toBe('hub-study');
    });
  }

  test("does not keep a Hub's activities on screen when the next one is off", async ({ page }) => {
    await page.route(`${STUDY}/**`, (route) => route.abort('connectionrefused'));
    await page.setViewportSize({ width: 1200, height: 800 });
    await page.goto('/#/activities');
    await expect(page.getByRole('main')).toContainText('Watch TV');

    await page.getByRole('button', { name: /^Den/ }).click();
    await page.getByRole('menuitemradio', { name: 'Study' }).click();

    await expect(page.getByText('Now using Study')).toBeVisible();
    await expect(page.getByRole('main')).not.toContainText('Watch TV');
  });
});
