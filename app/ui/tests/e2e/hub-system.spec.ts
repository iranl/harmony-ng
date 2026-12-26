import AxeBuilder from '@axe-core/playwright';
import { expect, test, type Page, type Request, type WebSocketRoute } from '@playwright/test';
import { pendingPushEvent } from './support/rf-status.ts';
import { expectSnackbarAbove, scrollToEnd } from './support/snackbar.ts';

const KERNEL_6 = 'Linux version 6.18.65-harmony (harmony@harmony-ng) (gcc 12.4.0) #1 Thu Dec 10';
const KERNEL_STOCK = 'Linux version 2.6.31 (logitech@build) (gcc version 4.3.3) #1 Mon Jan 1 2018';

/**
 * A Hub with sign-in off (everybody is admin) whose socket opens, for the Hub and System pages
 * and the app-wide update. `vite preview` has no Hub, so these routes answer as one. `down` takes
 * it out of reach: its socket closes and every request fails, as while its services restart.
 */
async function fakeHub(page: Page) {
  const hub = {
    down: false,
    settings: {
      ok: true,
      hub_name: 'Test Hub',
      timezone: 'Europe/Amsterdam',
      ntp_server: '',
      led_mode: 'green',
      mdns_enabled: true,
      dry_run: false,
      update_repo: '',
      update_repo_default: 'https://example.com/ota',
    } as Record<string, unknown>,
    update: {
      current_version: '4.0.0',
      remote_version: '4.0.0',
      update_available: false,
      updating: false,
      update_state: 'idle',
      channel: 'stable',
      // Checked an hour ago, as a Hub that checks by itself: the app does not ask on open.
      last_check: Math.floor(Date.now() / 1000) - 3600,
    } as Record<string, unknown>,
    info: {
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
    } as Record<string, unknown>,
    services: { ok: true, rf_enabled: true, rf_running: true, bt_enabled: true, bt_running: true },
    posts: [] as { path: string; body: unknown }[],
    logReads: [] as string[],
    sockets: [] as WebSocketRoute[],
  };

  const answers: Record<string, (request: Request) => unknown> = {
    '/api/auth/me': () => ({ ok: true, auth_enabled: false, authenticated: false }),
    '/api/settings': (request) => {
      if (request.method() === 'POST') Object.assign(hub.settings, request.postDataJSON());
      return hub.settings;
    },
    '/api/update-status': () => hub.update,
    '/api/update-apply': () => {
      hub.update = { ...hub.update, updating: true, update_state: 'running' };
      return { ok: true, update_run: 'run-1' };
    },
    '/api/system-info': () => hub.info,
    '/api/disk-space': () => ({
      ok: true,
      total_kb: 102400,
      free_kb: 51200,
      used_kb: 51200,
      cache_total_kb: 102400,
      cache_free_kb: 51200,
      cache_used_kb: 51200,
      cache_shared: true,
    }),
    '/api/services': () => hub.services,
    '/api/services/rf-toggle': (request) => {
      const { enable } = request.postDataJSON() as { enable: boolean };
      hub.services = { ...hub.services, rf_enabled: enable, rf_running: enable };
      return { ok: true };
    },
    '/api/logs': (request) => {
      const source = new URL(request.url()).searchParams.get('source') ?? 'daemon';
      hub.logReads.push(source);
      return { ok: true, source, logs: `${source}: line ${hub.logReads.length}` };
    },
    '/api/system-action': () => ({ ok: true }),
    '/api/kernel-packages': () => ({ ok: true, build: '', packages: [], busy: false, message: '' }),
    '/api/status': () => ({ ok: true, uptime_sec: 101520, free_kb: 51200, cache_free_kb: 0 }),
    '/api/network-status': () => ({ ok: true, mode: 'ethernet', ip: '192.0.2.10' }),
    '/api/plugins': () => ({ ok: true, plugins: [] }),
    '/api/plugins/marketplace': () => ({ marketplace: [] }),
    '/api/inventory': () => ({ devices: [] }),
    '/api/activities': () => ({ activities: [] }),
  };

  await page.route('**/health', (route) =>
    hub.down ? route.abort() : route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/**', (route) => {
    const request = route.request();
    const { pathname } = new URL(request.url());
    const answer = answers[pathname];
    if (hub.down || !answer) return route.abort();
    if (request.method() === 'POST')
      hub.posts.push({ path: pathname, body: request.postDataJSON() });
    return route.fulfill({ json: answer(request) });
  });
  await page.routeWebSocket('**/ws', (socket) => {
    if (hub.down) socket.close();
    else hub.sockets.push(socket);
  });

  return {
    hub,
    /** The Hub's services stop: its socket closes and nothing answers until `up`. */
    goDown() {
      hub.down = true;
      for (const socket of hub.sockets.splice(0)) socket.close();
    },
    up() {
      hub.down = false;
    },
  };
}

test('sums up the Hub’s state under the Settings pages', async ({ page }) => {
  await fakeHub(page);
  await page.goto('/#/settings');
  const list = page.getByRole('list', { name: 'Settings' });
  await expect(list.getByRole('link', { name: /^Network/ })).toContainText('Ethernet · 192.0.2.10');
  await expect(list.getByRole('link', { name: /^Plugins/ })).toContainText('None installed');
  await expect(list.getByRole('link', { name: /^Updates/ })).toContainText(
    'Hub and remotes up to date',
  );
  await expect(list.getByRole('link', { name: /^System/ })).toContainText(
    'Up 1 d 4 h · 50.0 MB free',
  );
});

test.describe('Hub page', () => {
  test('saves only what changed, and shows what the Hub stored after a reload', async ({
    page,
  }) => {
    const { hub } = await fakeHub(page);
    await page.goto('/#/settings/hub');
    const name = page.getByRole('textbox', { name: 'Hub name' });
    await expect(name).toHaveValue('Test Hub');
    const save = page.getByRole('button', { name: 'Save' });
    await expect(save).toBeDisabled();

    await name.fill('  Living room  ');
    await page.getByRole('combobox', { name: 'Time zone' }).selectOption('Europe/Lisbon');
    await page.getByRole('radio', { name: 'Amber' }).check();
    await save.click();

    await expect(page.getByText('Hub settings saved')).toBeVisible();
    await expect(save).toBeDisabled();
    expect(hub.posts).toEqual([
      {
        path: '/api/settings',
        body: { hub_name: 'Living room', timezone: 'Europe/Lisbon', led_mode: 'amber' },
      },
    ]);

    await page.reload();
    await expect(name).toHaveValue('Living room');
    await expect(page.getByRole('combobox', { name: 'Time zone' })).toHaveValue('Europe/Lisbon');
    await expect(page.getByRole('radio', { name: 'Amber' })).toBeChecked();
  });

  // Both layouts of the shell (a phone, full width; a wide window, beside the rail), with the bar
  // stuck to the bottom and resting at the end of the page, on the content's bottom padding.
  for (const [layout, viewport] of [
    ['phone', { width: 390, height: 700 }],
    ['wide', { width: 1280, height: 600 }],
  ] as const) {
    for (const end of [false, true]) {
      test(`keeps the snackbar above the Save bar on a ${layout}${end ? ', at the end' : ''}`, async ({
        page,
      }) => {
        await page.setViewportSize(viewport);
        await fakeHub(page);
        await page.goto('/#/settings/hub');
        await page.getByRole('textbox', { name: 'Hub name' }).fill('Living room');
        await page.getByRole('button', { name: 'Save' }).click();
        if (end) await scrollToEnd(page);

        await expectSnackbarAbove(page, 'Hub settings saved');
      });
    }
  }

  test('keeps Push offered while the Hub page has unsaved changes, which a push does not carry', async ({
    page,
  }) => {
    const { hub } = await fakeHub(page);
    await page.goto('/#/settings/hub');
    const name = page.getByRole('textbox', { name: 'Hub name' });
    await expect(name).toHaveValue('Test Hub');
    hub.sockets[0]!.send(pendingPushEvent(1));
    const push = page.getByRole('button', { name: 'Push to remote' });
    await expect(push).toBeVisible();

    await name.fill('Living room');
    await expect(page.getByRole('button', { name: 'Save' })).toBeEnabled();
    await expect(push).toBeVisible();
    await expect(page.getByText('Save the changes on this page first.')).toBeHidden();
  });

  test('keeps the snackbar above a Save bar that grows', async ({ page }) => {
    await page.setViewportSize({ width: 320, height: 640 });
    await fakeHub(page);
    await page.goto('/#/settings/hub');
    const name = page.getByRole('textbox', { name: 'Hub name' });
    await name.fill('Living room');
    await page.getByRole('button', { name: 'Save' }).click();
    await expect(page.getByText('Hub settings saved')).toBeVisible();
    await scrollToEnd(page);

    // The form's problem goes over the button: the bar gets taller under the snackbar.
    await name.fill('');
    await expect(page.locator('.save-bar').getByText('Enter a name for the Hub.')).toBeVisible();
    await expectSnackbarAbove(page, 'Hub settings saved');
  });
});

test.describe('Software update', () => {
  test('hides an offer until a newer version comes', async ({ page }) => {
    const { hub } = await fakeHub(page);
    hub.update = { ...hub.update, update_available: true, remote_version: '4.1.0' };
    await page.goto('/');
    await expect(page.getByText('Version 4.1.0 is available.')).toBeVisible();

    await page.getByRole('button', { name: 'Hide until the next version' }).click();
    await expect(page.getByText('Version 4.1.0 is available.')).toHaveCount(0);
    await page.reload();
    // The app is back: the Remote tab's title names the state, whatever it is.
    await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
    await expect(page.getByText('Version 4.1.0 is available.')).toHaveCount(0);

    hub.update = { ...hub.update, remote_version: '4.2.0' };
    await page.reload();
    await expect(page.getByText('Version 4.2.0 is available.')).toBeVisible();
  });

  for (const { locale, width, see, hide } of [
    { locale: 'en-US', width: 360, see: 'See updates', hide: 'Hide until the next version' },
    { locale: 'en-US', width: 390, see: 'See updates', hide: 'Hide until the next version' },
    {
      locale: 'fr-FR',
      width: 430,
      see: 'Voir les mises à jour',
      hide: 'Masquer jusqu’à la prochaine version',
    },
  ]) {
    test.describe(`in ${locale}, at ${width} px`, () => {
      test.use({ locale, viewport: { width, height: 740 } });

      test('keeps the close button of the offer beside its action', async ({ page }) => {
        const { hub } = await fakeHub(page);
        hub.update = { ...hub.update, update_available: true, remote_version: '4.1.0' };
        await page.goto('/');
        await expect(page.getByRole('status').filter({ hasText: '4.1.0' })).toBeVisible();

        const action = (await page.getByRole('button', { name: see }).boundingBox())!;
        const close = (await page.getByRole('button', { name: hide }).boundingBox())!;
        expect(close.x).toBeGreaterThanOrEqual(action.x + action.width);
        expect(close.y + close.height / 2).toBeCloseTo(action.y + action.height / 2, 0);
      });
    });
  }

  test('installs from the Updates screen, blocks the app through the restart and the lost connection, then says the new version', async ({
    page,
  }) => {
    test.setTimeout(60_000);
    const { hub, goDown, up } = await fakeHub(page);
    hub.update = { ...hub.update, update_available: true, remote_version: '4.1.0' };
    await page.goto('/');

    // The banner leads to the Updates screen, which holds every update in order.
    await page.getByRole('button', { name: 'See updates' }).click();
    await expect(page).toHaveURL(/#\/settings\/updates$/);
    const row = page.getByRole('list', { name: '1 · Hub' }).getByRole('listitem');
    await expect(row).toContainText('4.0.0 → 4.1.0 · Update available');
    await row.getByRole('button', { name: 'Update', exact: true }).click();
    const confirm = page.getByRole('dialog', { name: 'Install the update?' });
    await confirm.getByRole('button', { name: 'Install' }).click();
    expect(hub.posts).toEqual([{ path: '/api/update-apply', body: {} }]);

    const overlay = page.getByRole('alertdialog', { name: 'Updating the Hub' });
    await expect(overlay).toBeVisible();
    await expect(overlay.getByRole('status')).toHaveText('Downloading and installing…');
    hub.update = { ...hub.update, update_step: '[2] Writing the system' };
    await expect(overlay.getByText('Writing the system')).toBeVisible();

    hub.update = { ...hub.update, update_state: 'restarting' };
    await expect(overlay.getByRole('status')).toHaveText('Restarting the Hub services…');

    goDown();
    await expect(overlay.getByRole('status')).toHaveText('Waiting for the Hub to come back…');
    // The app stays blocked while the Hub is away.
    await expect(overlay).toBeVisible();

    hub.update = {
      current_version: '4.1.0',
      remote_version: '4.1.0',
      update_available: false,
      updating: false,
      update_state: 'idle',
      channel: 'stable',
    };
    up();
    await expect(page.getByText('The Hub runs version 4.1.0.')).toBeVisible({ timeout: 30_000 });
    await expect(overlay).toHaveCount(0);
    await expect(page.getByRole('button', { name: 'Reload the app' })).toBeVisible();
  });
});

test.describe('An update the Hub went back from', () => {
  for (const width of [390, 1280]) {
    test(`says what happened, and lets it be tried again, at ${width} px`, async ({ page }) => {
      await page.setViewportSize({ width, height: 900 });
      await page.emulateMedia({ reducedMotion: 'reduce' });
      const { hub } = await fakeHub(page);
      hub.update = {
        ...hub.update,
        update_available: true,
        remote_version: 'v4.1.0',
        update_rolled_back: { version: '4.1.0', to: '4.0.0', reason: 'hub_rf' },
      };
      await page.goto('/');
      const message = 'Version 4.1.0 did not work: back to 4.0.0.';
      const banner = page.getByRole('status').filter({ hasText: message });
      await expect(banner).toBeVisible();
      await expect(page.getByText('Version 4.1.0 is available.')).toHaveCount(0);

      await page.getByRole('button', { name: 'See updates' }).click();
      const notice = page.getByRole('region', { name: message });
      await expect(notice).toContainText('talks to the Harmony remotes did not work');
      await expect(notice).toContainText('Pair again any Bluetooth device or remote');
      await expect(page.getByRole('button', { name: 'Update all' })).toBeDisabled();
      const { violations } = await new AxeBuilder({ page }).analyze();
      expect(violations).toEqual([]);
      expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
        width,
      );

      await page.getByRole('button', { name: 'Hide until the next version' }).click();
      await expect(banner).toHaveCount(0);
      await page.reload();
      await expect(notice).toBeVisible();
      await expect(banner).toHaveCount(0);

      const row = page.getByRole('list', { name: '1 · Hub' }).getByRole('listitem');
      await expect(row).toContainText('4.0.0 → 4.1.0 · Did not work last time');
      await row.getByRole('button', { name: 'Retry' }).click();
      const confirm = page.getByRole('dialog', { name: 'Install the update?' });
      await confirm.getByRole('button', { name: 'Install' }).click();
      await expect(page.getByRole('alertdialog', { name: 'Updating the Hub' })).toBeVisible();
      expect(hub.posts).toEqual([{ path: '/api/update-apply', body: {} }]);
    });
  }
});

test.describe('System page', () => {
  test('shows the system, reads the logs on demand and on a timer, and switches a service', async ({
    page,
  }) => {
    const { hub } = await fakeHub(page);
    await page.goto('/#/settings/system');
    await expect(page.getByText('6.18.65-harmony')).toBeVisible();
    // Linux 6.18 goes back to the stock firmware over SSH only.
    await expect(page.getByRole('button', { name: 'Revert' })).toBeDisabled();

    const log = page.getByLabel('Log text');
    await expect(log).toContainText('daemon: line');
    await page.getByRole('combobox', { name: 'Log' }).selectOption('rf');
    await expect(log).toContainText('rf: line');

    const autoRefresh = page.getByRole('switch', { name: 'Refresh every 3 seconds' });
    const before = hub.logReads.length;
    await autoRefresh.check();
    await expect.poll(() => hub.logReads.length, { timeout: 8_000 }).toBeGreaterThan(before + 1);
    await autoRefresh.uncheck();
    const stopped = hub.logReads.length;
    await page.waitForTimeout(3_500);
    expect(hub.logReads.length).toBe(stopped);

    const rf = page.getByRole('listitem').filter({ hasText: 'hub_rf' });
    await rf.getByRole('button', { name: 'Turn off' }).click();
    await page
      .getByRole('alertdialog', { name: 'Turn the RF receiver off?' })
      .getByRole('button', { name: 'Turn off' })
      .click();
    await expect(rf.getByText('Off', { exact: true })).toBeVisible();
    expect(hub.posts).toContainEqual({ path: '/api/services/rf-toggle', body: { enable: false } });
  });

  test('reverts a stock-kernel Hub after the warning and the typed word', async ({ page }) => {
    const { hub } = await fakeHub(page);
    hub.info = { ...hub.info, kernel: KERNEL_STOCK };
    await page.goto('/#/settings/system');

    await page.getByRole('button', { name: 'Revert' }).click();
    await page
      .getByRole('alertdialog', { name: 'Revert to the stock firmware?' })
      .getByRole('button', { name: 'Continue' })
      .click();
    const confirm = page.getByRole('alertdialog', { name: 'Type RESET to revert' });
    await expect(confirm.getByRole('button', { name: 'Revert now' })).toBeDisabled();
    await confirm.getByRole('textbox', { name: 'Type RESET' }).fill('RESET');
    await confirm.getByRole('button', { name: 'Revert now' }).click();

    await expect(
      page.getByRole('alertdialog', { name: 'Reverting to the stock firmware' }),
    ).toBeVisible();
    expect(hub.posts).toEqual([
      { path: '/api/system-action', body: { action: 'factory_reset', confirm: 'RESET' } },
    ]);
  });
});
