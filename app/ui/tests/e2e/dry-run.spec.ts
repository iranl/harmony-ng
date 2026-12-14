import { expect, test } from '@playwright/test';

const banner = 'Dry run on: nothing goes out over infrared, Bluetooth or MQTT.';

// A Hub with sign-in off whose socket opens, so the shell reads the dry run from its settings.
test('warns of a dry run, turns it off and follows the Hub turning it on again', async ({
  page,
}) => {
  let dryRun = true;
  const posted: unknown[] = [];
  let socket: { send(message: string): void } | null = null;
  await page.routeWebSocket('**/ws', (ws) => void (socket = ws));
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/settings', (route) => {
    if (route.request().method() === 'POST') {
      const body = route.request().postDataJSON() as { dry_run: boolean };
      posted.push(body);
      dryRun = body.dry_run;
    }
    return route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: dryRun } });
  });
  await page.goto('/');

  await expect(page.getByText(banner)).toBeVisible();
  await page.getByRole('button', { name: 'Turn off' }).click();
  await expect(page.getByText(banner)).toHaveCount(0);
  expect(posted).toEqual([{ dry_run: false }]);

  dryRun = true;
  socket!.send(JSON.stringify({ type: 'config_changed', seq: 1, ts: 1, files: ['settings'] }));
  await expect(page.getByText(banner)).toBeVisible();
});
