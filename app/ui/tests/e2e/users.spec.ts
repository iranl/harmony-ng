import { expect, test, type Page } from '@playwright/test';
import { FakeHub } from './support/fake-hub.ts';

const ADMIN_ONLY = 'This page is for administrators';

async function signIn(page: Page, username: string, password: string): Promise<void> {
  await page.getByLabel('User name').fill(username);
  await page.getByLabel('Password', { exact: true }).fill(password);
  await page.getByRole('button', { name: 'Sign in' }).click();
}

const hubWithAccounts = () =>
  new FakeHub({
    accounts: {
      admin: { password: 'secret', role: 'admin' },
      bob: { password: 'pw', role: 'user' },
    },
  });

/** Every route of the app, and whether it is for admins only (routes.ts `adminOnly`). */
const ROUTES: [string, boolean][] = [
  ['/remote', false],
  ['/activities', false],
  ['/devices', false],
  ['/devices/tv', false],
  ['/devices/tv/commands', false],
  ['/settings', false],
  ['/settings/users', false],
  ['/settings/hubs', false],
  ['/settings/app', false],
  ['/activities/1/edit', true],
  ['/settings/hub', true],
  ['/settings/remotes', true],
  ['/settings/remotes/1', true],
  ['/settings/remotes/1/buttons', true],
  ['/settings/bluetooth', true],
  ['/settings/integrations', true],
  ['/settings/network', true],
  ['/settings/plugins', true],
  ['/settings/backup', true],
  ['/settings/system', true],
];

for (const [role, username, password] of [
  ['admin', 'admin', 'secret'],
  ['user', 'bob', 'pw'],
] as const) {
  test(`opens every route as ${role} only where the role may`, async ({ page }) => {
    await hubWithAccounts().install(page);
    await page.goto('/#/remote');
    await signIn(page, username, password);
    await expect(page.getByRole('heading', { name: 'Remote' })).toBeVisible();

    for (const [path, adminOnly] of ROUTES) {
      await page.evaluate((hash) => (location.hash = hash), path);
      await expect(page).toHaveURL(new RegExp(`#${path}$`));
      await expect(page.locator('h1').first()).toBeVisible();
      await expect(page.getByText(ADMIN_ONLY), path).toHaveCount(
        role === 'user' && adminOnly ? 1 : 0,
      );
    }
  });
}

test('keeps the admin parts of Users and access from the user role, which the Hub refuses too', async ({
  page,
}) => {
  const hub = hubWithAccounts();
  await hub.install(page);
  await page.goto('/#/settings/users');
  await signIn(page, 'bob', 'pw');

  await expect(page.getByRole('list', { name: 'Access tokens' })).toBeVisible();
  await expect(page.getByRole('switch', { name: 'Require sign-in' })).toHaveCount(0);
  await expect(page.getByRole('list', { name: 'Accounts' })).toHaveCount(0);
  expect(hub.requests).not.toContain('GET /api/users');

  const refused = await page.evaluate(async () => {
    const token = localStorage.getItem('harmony-ng.session.token');
    const response = await fetch('/api/users', { headers: { Authorization: `Bearer ${token}` } });
    return response.status;
  });
  expect(refused).toBe(403);
});

test('creates a user with a role, who signs in elsewhere and is shut out once deleted', async ({
  page,
  browser,
}) => {
  const hub = hubWithAccounts();
  await hub.install(page);
  await page.goto('/#/settings/users');
  await signIn(page, 'admin', 'secret');

  await page.getByRole('button', { name: 'Add an account' }).click();
  const sheet = page.getByRole('dialog', { name: 'Add an account' });
  await sheet.getByLabel('User name').fill('carol');
  await sheet.getByLabel('Password', { exact: true }).fill('carol-pw');
  await sheet.getByRole('radio', { name: /^User/ }).check();
  await sheet.getByRole('button', { name: 'Add' }).click();
  await expect(page.getByRole('list', { name: 'Accounts' })).toContainText('carol');
  expect(hub.accounts.get('carol')?.role).toBe('user');

  // Carol on another device: her own session, the user role's pages.
  const other = await browser.newContext();
  const carol = await other.newPage();
  await hub.install(carol);
  await carol.goto('/#/settings');
  await signIn(carol, 'carol', 'carol-pw');
  await expect(carol.getByRole('list', { name: 'Settings' }).getByRole('link')).toHaveText([
    /Users and access/,
    /Hubs/,
    /App/,
  ]);

  await page.getByRole('button', { name: 'Options for carol' }).click();
  await page.getByRole('menuitem', { name: 'Delete' }).click();
  await page
    .getByRole('alertdialog', { name: 'Delete carol?' })
    .getByRole('button', { name: 'Delete' })
    .click();
  await expect(page.getByRole('list', { name: 'Accounts' })).not.toContainText('carol');

  // Her next request is refused: the sign-in card comes back over the same screen.
  await carol.getByRole('link', { name: /Users and access/ }).click();
  await expect(carol.getByRole('heading', { name: 'Sign in' })).toBeVisible();
  await expect(carol).toHaveURL(/#\/settings\/users$/);
  await other.close();
});

test('asks for the sign-in again once the session ran out', async ({ page }) => {
  const hub = hubWithAccounts();
  await hub.install(page);
  await page.goto('/#/settings');
  await signIn(page, 'admin', 'secret');
  await expect(page.getByRole('heading', { name: 'Settings' })).toBeVisible();

  hub.expireSessions();
  await page.reload();

  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();
  expect(await page.evaluate(() => localStorage.getItem('harmony-ng.session.token'))).toBeNull();
});

test('makes an access token shown once, and revokes it', async ({ page, context }) => {
  await context.grantPermissions(['clipboard-read', 'clipboard-write']);
  const hub = hubWithAccounts();
  await hub.install(page);
  await page.goto('/#/settings/users');
  await signIn(page, 'admin', 'secret');

  await page.getByRole('button', { name: /Make an access token/ }).click();
  const sheet = page.getByRole('dialog', { name: 'Make an access token' });
  await sheet.getByLabel('Name').fill('Home Assistant');
  await sheet.getByRole('radio', { name: /^Administrator/ }).check();
  await sheet.getByRole('button', { name: 'Make' }).click();

  const shown = page.getByRole('dialog', { name: 'Access token made' });
  const secret = [...hub.tokens.values()][0].secret;
  await expect(shown.getByLabel('Access token')).toHaveValue(secret);
  await shown.getByRole('button', { name: 'Copy' }).click();
  await expect(shown).toHaveCount(0);
  expect(await page.evaluate(() => navigator.clipboard.readText())).toBe(secret);
  await expect(page.getByText(secret)).toHaveCount(0);

  const list = page.getByRole('list', { name: 'Access tokens' });
  await expect(list).toContainText('Home Assistant');
  await list.getByRole('button', { name: 'Revoke Home Assistant' }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Revoke' }).click();
  await expect(list.getByRole('button', { name: 'Revoke Home Assistant' })).toHaveCount(0);
  expect(hub.tokens.size).toBe(0);
});

test('turns sign-in on, stays signed in, and offers the accounts and tokens to check', async ({
  page,
}) => {
  const hub = new FakeHub({ authEnabled: false, accounts: {} });
  hub.accounts.set('guest', { password: 'x', role: 'admin' });
  hub.addToken('guest', 'Old script', 'admin');
  await hub.install(page);
  await page.goto('/#/settings/users');

  await page.getByRole('switch', { name: 'Require sign-in' }).click();
  const sheet = page.getByRole('dialog', { name: 'Turn on sign-in' });
  await sheet.getByLabel('Administrator name').fill('admin');
  await sheet.getByLabel('Password', { exact: true }).fill('secret');
  await sheet.getByRole('button', { name: 'Turn on' }).click();

  const check = page.getByRole('dialog', { name: 'Check accounts and access tokens' });
  await expect(check).toContainText('Account guest (Administrator)');
  await expect(check).toContainText('Access token Old script (Administrator, guest)');
  await check.getByRole('button', { name: /Delete Account guest/ }).click();
  // The account took its token with it: nothing is left to check.
  await expect(check).toHaveCount(0);
  expect([...hub.accounts.keys()]).toEqual(['admin']);
  expect(hub.tokens.size).toBe(0);

  await expect(page.getByRole('switch', { name: 'Require sign-in' })).toBeChecked();
  await expect(page.getByRole('list', { name: 'Account', exact: true })).toContainText('admin');
  await expect(page.getByRole('heading', { name: 'Sign in' })).toHaveCount(0);
});
