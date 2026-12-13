import { expect, test } from '@playwright/test';

/**
 * A Hub with sign-in on (docs/API.md 11.2): `/api/auth/me` knows only the token the login gave.
 * `vite preview` has no Hub, so these routes answer as one.
 */
test('signs in over the current screen, then keeps the session after a reload', async ({
  page,
}) => {
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) => {
    const signedIn = route.request().headers().authorization === 'Bearer hht_e2e';
    return route.fulfill(
      signedIn
        ? {
            json: {
              ok: true,
              auth_enabled: true,
              authenticated: true,
              username: 'admin',
              role: 'admin',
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
              role: 'admin',
            },
          }
        : { status: 401, json: { ok: false, error: 'Invalid username or password' } },
    );
  });

  await page.goto('/#/devices');
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible();

  await page.getByLabel('User name').fill('admin');
  await page.getByLabel('Password', { exact: true }).fill('wrong');
  await page.getByRole('button', { name: 'Sign in' }).click();
  await expect(page.getByRole('alert')).toHaveText('Wrong user name or password.');

  await page.getByLabel('Password', { exact: true }).fill('secret');
  await page.getByRole('button', { name: 'Sign in' }).click();
  await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
  await expect(page).toHaveURL(/#\/devices$/);

  await page.reload();
  await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
  await expect(page.getByRole('heading', { name: 'Sign in' })).toHaveCount(0);
});
