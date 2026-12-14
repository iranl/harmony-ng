import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';
import { expectSnackbarAbove, scrollToEnd } from './support/snackbar.ts';

/**
 * Settings, Remotes against a Hub with sign-in off (docs/API.md 7): its answers follow the Hub's
 * contract, with placeholder addresses, and its socket pushes `rf_status` events as hub_rf does.
 */
const ota = {
  in_progress: false,
  slot: 0,
  status: 0,
  sent_bytes: 0,
  total_bytes: 0,
  sent_chunks: 0,
  total_chunks: 0,
  error: '',
};

const elite = {
  slot: 1,
  name: 'Harmony Elite (Slot 1)',
  model: 'elite',
  model_name: 'Harmony Elite',
  has_screen: true,
  supports_ota: true,
  active: true,
  in_sync: true,
  address: '12345678',
  rf_address: '12345678',
  sw_version: '4.0.0',
  ota_available: true,
  ota_sent: null,
  needs_usb: false,
  config_version: 34,
  battery: {
    percent: 73,
    charging: true,
    voltage_mv: 4030,
    reported_at: 1797191937,
    restored: false,
  },
  link: {
    frames_rx: 6740,
    acked_sent: 6,
    acked_ok: 6,
    retries: 0,
    naks: 38,
    key_events: 650,
    key_events_lost: 0,
    key_lost_press: 0,
    key_lost_release: 0,
    key_lost_other: 0,
    last_seen_s: 32,
  },
};

const empty = (slot: number) => ({
  slot,
  name: `Harmony Remote (Slot ${slot})`,
  model: 'unknown',
  model_name: null,
  has_screen: true,
  active: false,
  in_sync: false,
  address: 'None',
  rf_address: 'None',
  sw_version: 'unknown',
  ota_available: false,
  config_version: 0,
});

type RfStatus = Record<string, unknown>;

function rfStatus(extra: RfStatus = {}): RfStatus {
  return {
    running: true,
    ok: true,
    fw_version: 'v39.00',
    paired: true,
    rf_address: 'A1B2C3D4',
    hub_rf_address: 'A1B2C3D4',
    pairing_active: false,
    sync_pending: false,
    sync_pending_slot: 0,
    sync_pending_diff: 'Hub configuration changed. Push settings to sync.',
    hub_config_version: 34,
    ota,
    slots: [elite, empty(2), empty(3), empty(4), empty(5), empty(6)],
    ...extra,
  };
}

const remoteConfig = {
  slot: 1,
  brightness: 3,
  timeout: 15,
  touchEnabled: true,
  confirmActivity: true,
  gyroEnabled: true,
  btnBacklight: 1,
  nightStart: 22,
  nightEnd: 7,
  capButtonsEnabled: true,
  touchSensitivity: 2,
  language: 'en',
  theme: 'classic',
  layout: 'grid',
  physicalNavEnabled: false,
  fontSize: 'normal',
  numpadEnabled: true,
  noScreen: false,
  debugLogging: false,
};

interface FakeHub {
  posts: { path: string; body: unknown }[];
  /** Pushes an `rf_status` event and makes it the answer of `GET /api/rf/status`. */
  push(status: RfStatus): void;
}

async function fakeHub(page: Page): Promise<FakeHub> {
  let status = rfStatus();
  let config: Record<string, unknown> = remoteConfig;
  let seq = 1;
  let socket: WebSocketRoute | null = null;
  const posts: FakeHub['posts'] = [];

  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/settings', (route) =>
    route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: false } }),
  );
  await page.route('**/api/services', (route) =>
    route.fulfill({
      json: { ok: true, rf_enabled: true, rf_running: true, bt_enabled: true, bt_running: true },
    }),
  );
  await page.route('**/api/rf/**', async (route) => {
    const request = route.request();
    const url = new URL(request.url());
    if (request.method() === 'POST') {
      posts.push({ path: url.pathname + url.search, body: request.postDataJSON() });
      if (url.pathname === '/api/rf/remote-config') {
        config = request.postDataJSON() as Record<string, unknown>;
      }
      return route.fulfill({ json: { ok: true } });
    }
    if (url.pathname === '/api/rf/remote-config') return route.fulfill({ json: config });
    return route.fulfill({ json: status });
  });
  await page.routeWebSocket('**/ws', (ws) => {
    socket = ws;
    ws.send(
      JSON.stringify({
        type: 'snapshot',
        hub: { hub_name: 'Test Hub', version: '4.0.0.24', auth_enabled: false },
        activity_state: null,
        bt_status: null,
        rf_status: { type: 'rf_status', ...status },
        mqtt_status: null,
        config: { files: {} },
        seq,
        ts: 1,
      }),
    );
  });

  return {
    posts,
    push(next) {
      status = next;
      seq += 1;
      socket!.send(JSON.stringify({ type: 'rf_status', seq, ts: seq, ...next }));
    },
  };
}

test('pairs, updates and unpairs the remotes of the Hub', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings');

  await page.getByRole('link', { name: /Remotes.*Harmony Elite · 73% · in sync/ }).click();
  const slot1 = page.getByRole('list', { name: 'Slot 1' });
  await expect(slot1.getByText('Battery')).toBeVisible();
  await expect(slot1.getByText('73% · 4.03 V · charging')).toBeVisible();
  // The Hub runs a development build and the remote reports its first three fields.
  await expect(slot1.getByText(/RF carries three version fields/)).toBeVisible();

  // Pairing into slot 3, then closing the window.
  await page.getByRole('button', { name: 'Pair a remote to slot 3' }).click();
  hub.push(rfStatus({ pairing_active: true }));
  await expect(page.getByText('Open for 30 seconds: the next remote joins slot 3')).toBeVisible();
  await page.getByRole('button', { name: 'Cancel pairing' }).click();
  hub.push(rfStatus());
  await expect(page.getByText('Closed')).toBeVisible();

  // The update: confirmed, followed on the card and in the banner over every screen.
  await slot1.getByRole('button', { name: 'Update' }).click();
  await page.getByRole('button', { name: 'Start the update' }).click();
  const sending = (sent: number) =>
    rfStatus({
      ota: { ...ota, in_progress: true, slot: 1, status: 1, sent_chunks: sent, total_chunks: 100 },
    });
  hub.push(sending(40));
  await expect(slot1.getByText(/Sending the update: 40%/)).toBeVisible();
  await expect(
    page.getByText('Updating the remote in slot 1: 40%. Keep it near the Hub.'),
  ).toBeVisible();
  await expect(page.getByRole('button', { name: 'Unpair all' })).toBeDisabled();
  await page.getByRole('button', { name: 'Back' }).click();
  hub.push(sending(80));
  await expect(
    page.getByText('Updating the remote in slot 1: 80%. Keep it near the Hub.'),
  ).toBeVisible();
  hub.push(rfStatus({ ota: { ...ota, slot: 1, status: 2 } }));
  await expect(page.getByText(/Updating the remote in slot 1/)).toHaveCount(0);

  // Unpair all asks first.
  await page.getByRole('link', { name: /Remotes/ }).click();
  await page.getByRole('button', { name: 'Unpair all' }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Unpair all' }).click();

  expect(hub.posts.map((post) => post.path)).toEqual([
    '/api/rf/pair?slot=3',
    '/api/rf/stop-pair',
    '/api/rf/ota-start?slot=1',
    '/api/rf/unpair?slot=0',
  ]);
});

test('saves the settings of a remote, headless only after two confirmations', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/1');

  await page.getByRole('button', { name: /Theme/ }).click();
  // The sheet closes on the pick.
  await page.getByRole('radio', { name: 'Dark' }).click();
  await page.getByRole('switch', { name: /Headless/ }).click();
  await page.getByRole('button', { name: 'Continue' }).click();
  await page.getByRole('button', { name: 'Turn the screen off' }).click();
  await expect(page.getByRole('switch', { name: /Headless/ })).toHaveAttribute(
    'aria-checked',
    'true',
  );
  await page.getByRole('button', { name: 'Save and send' }).click();

  await expect(
    page.getByText('Saved. A remote that is asleep gets the settings when it wakes.'),
  ).toBeVisible();
  // The page shows what the Hub stored, read again after the save.
  await expect(page.getByRole('button', { name: /Theme/ })).toContainText('Dark');
  await expect(page.getByRole('button', { name: 'Save and send' })).toBeDisabled();
  expect(hub.posts).toEqual([
    {
      path: '/api/rf/remote-config?slot=1',
      // Every setting goes back: the Hub replaces the whole file.
      body: expect.objectContaining({
        ...remoteConfig,
        theme: 'dark',
        noScreen: true,
        no_screen: 1,
      }),
    },
  ]);
});

test('pushes pending remote settings from the banner', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/remote');

  hub.push(
    rfStatus({
      sync_pending: true,
      sync_pending_slot: 1,
      sync_pending_diff: 'Theme: classic -> dark\nLanguage: en -> fr',
    }),
  );
  await expect(
    page.getByText('Remote settings changed for slot 1: push them to the remote.'),
  ).toBeVisible();
  await page.getByText('Pending changes').click();
  // One change per line, as the Hub wrote them.
  const diff = page.getByText(/^Theme: classic -> dark/);
  await expect(diff).toBeVisible();
  expect(await diff.innerText()).toBe('Theme: classic -> dark\nLanguage: en -> fr');
  await page.getByRole('button', { name: 'Push to remote' }).click();

  await expect(page.getByText('Settings sent to the remotes.')).toBeVisible();
  expect(hub.posts.map((post) => post.path)).toEqual(['/api/rf/push-config']);
});

test('keeps Push from a remote page with unsaved changes until they are saved', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  hub.push(rfStatus({ sync_pending: true, sync_pending_slot: 1 }));
  const push = page.getByRole('button', { name: 'Push to remote' });
  const hint = page.getByText('Save the changes on this page first.');
  await expect(push).toBeVisible();

  await page.getByRole('button', { name: /Theme/ }).click();
  await page.getByRole('radio', { name: 'Dark' }).click();
  await expect(push).toBeHidden();
  await expect(hint).toBeVisible();

  await page.getByRole('button', { name: 'Save and send' }).click();
  await expect(push).toBeVisible();
  await expect(hint).toBeHidden();
});

test('keeps the snackbar above the Save bar of a remote, at the end of the page', async ({
  page,
}) => {
  await page.setViewportSize({ width: 390, height: 700 });
  await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  await page.getByRole('button', { name: /Theme/ }).click();
  await page.getByRole('radio', { name: 'Dark' }).click();
  await page.getByRole('button', { name: 'Save and send' }).click();
  await scrollToEnd(page);

  await expectSnackbarAbove(
    page,
    'Saved. A remote that is asleep gets the settings when it wakes.',
  );
});

test('keeps the Save bar of a remote above the bottom navigation of a medium window', async ({
  page,
}) => {
  await page.setViewportSize({ width: 700, height: 520 });
  await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  const save = page.getByRole('button', { name: 'Save and send' });
  await expect(save).toBeVisible();

  const { y, height } = (await save.boundingBox())!;
  const navigation = (await page.getByRole('navigation', { name: 'Primary' }).boundingBox())!;
  expect(y + height).toBeLessThanOrEqual(navigation.y);
});
