import { expect, test, type Page } from '@playwright/test';

/**
 * A Hub with sign-in on (docs/API.md 11.2): `/api/auth/me` knows only the token the login gave,
 * until a logout ends it. `vite preview` has no Hub, so these routes answer as one. Returns the
 * Authorization headers the logouts came with. `role` is the account's.
 */
async function fakeHub(page: Page, role: 'admin' | 'user' = 'admin'): Promise<string[]> {
  let valid = true;
  const logouts: string[] = [];
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) => {
    const signedIn = valid && route.request().headers().authorization === 'Bearer hht_e2e';
    return route.fulfill(
      signedIn
        ? {
            json: {
              ok: true,
              auth_enabled: true,
              authenticated: true,
              username: 'admin',
              role,
            },
          }
        : { status: 401, json: { ok: false, error: 'Unauthorized' } },
    );
  });
  await page.route('**/api/auth/token', (route) => {
    const { password } = route.request().postDataJSON() as { password: string };
    return route.fulfill(
      password === 'secret'
        ? {
            json: {
              ok: true,
              access_token: 'hht_e2e',
              token_type: 'Bearer',
              expires_in: 86400,
              username: 'admin',
              role,
            },
          }
        : { status: 401, json: { ok: false, error: 'Invalid username or password' } },
    );
  });
  await page.route('**/api/auth/logout', (route) => {
    logouts.push(route.request().headers().authorization ?? '');
    valid = false;
    return route.fulfill({ json: { ok: true } });
  });
  return logouts;
}

async function signIn(page: Page, password = 'secret'): Promise<void> {
  await page.getByLabel('User name').fill('admin');
  await page.getByLabel('Password', { exact: true }).fill(password);
  await page.getByRole('button', { name: 'Sign in' }).click();
}

test('signs in over the current screen, then keeps the session after a reload', async ({
  page,
}) => {
  await fakeHub(page);

  await page.goto('/#/devices');
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();

  await signIn(page, 'wrong');
  await expect(page.getByRole('alert')).toHaveText('Wrong user name or password.');

  await signIn(page);
  await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
  await expect(page).toHaveURL(/#\/devices$/);

  await page.reload();
  await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
  await expect(page.getByRole('heading', { name: 'Sign in' })).toHaveCount(0);
});

test('signs out from Settings, Users and access, after a confirmation', async ({ page }) => {
  const logouts = await fakeHub(page);
  await page.goto('/#/settings');
  await signIn(page);

  await page.getByRole('link', { name: /Users and access/ }).click();
  await expect(page.getByRole('list', { name: 'Account', exact: true })).toContainText('admin');
  await page.getByRole('button', { name: 'Sign out' }).click();
  await page
    .getByRole('dialog', { name: 'Sign out?' })
    .getByRole('button', { name: 'Sign out' })
    .click();

  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();
  await expect(page).toHaveURL(/#\/settings\/users$/);
  expect(logouts).toEqual(['Bearer hht_e2e']);

  await page.reload();
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();
});

test('keeps the admin pages from the user role, also by their address', async ({ page }) => {
  await fakeHub(page, 'user');
  await page.goto('/#/settings');
  await signIn(page);

  const rows = page.getByRole('list', { name: 'Settings' }).getByRole('link');
  await expect(rows).toHaveText([/Users and access/, /Hubs/, /App/]);

  await page.goto('/#/settings/network');
  await expect(page.getByText('This page is for administrators', { exact: false })).toBeVisible();
});

/** Resolves true when `text` shows within `timeout` ms. */
function showsWithin(page: Page, text: string, timeout: number): Promise<boolean> {
  return page
    .getByText(text)
    .waitFor({ timeout })
    .then(
      () => true,
      () => false,
    );
}

test('shows no connection banner while the Hub only wants a sign-in', async ({ page }) => {
  await fakeHub(page);
  // Without a session the Hub refuses the socket's upgrade (401).
  await page.routeWebSocket('**/ws', (ws) => ws.close());

  await page.goto('/#/devices');
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();

  // Past the 2 s grace period and the probe that confirms the refusal.
  expect(await showsWithin(page, 'Connecting to the Hub…', 5000)).toBe(false);
  await expect(page.getByText('Hub unreachable')).toHaveCount(0);
});

test('still says the Hub is unreachable on the sign-in screen', async ({ page }) => {
  await fakeHub(page);
  let reachable = true;
  await page.route('**/health', (route) =>
    reachable ? route.fallback() : route.abort('connectionrefused'),
  );
  await page.routeWebSocket('**/ws', (ws) => ws.close());

  await page.goto('/#/devices');
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();
  reachable = false;

  await expect(page.getByText('Hub unreachable')).toBeVisible({ timeout: 15_000 });
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();
});
