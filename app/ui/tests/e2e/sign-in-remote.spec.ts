import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';

/**
 * A fake Hub with authentication on (docs/API.md 11): the page signs in on the sign-in card,
 * then the Remote tab lists the activities, starts one and sends one of its device's commands.
 * The WebSocket is answered only with the session token; without it the upgrade fails at
 * `vite preview`, as a Hub's 401 would.
 */
const SESSION = 'hht_e2e';

interface FakeHub {
  calls: Array<{ method: string; path: string; body: unknown }>;
}

async function fakeHub(page: Page): Promise<FakeHub> {
  const calls: FakeHub['calls'] = [];
  const sockets: WebSocketRoute[] = [];
  let current = { activity: '-1', state: 0 };
  let seq = 10;

  const activityState = () => ({
    type: 'activity_state',
    ...current,
    busy: false,
    sending: false,
    queued: null,
    seq: ++seq,
  });

  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/**', async (route) => {
    const request = route.request();
    const url = new URL(request.url());
    const body = request.postData() ? (JSON.parse(request.postData() ?? '{}') as unknown) : null;
    calls.push({ method: request.method(), path: url.pathname, body });
    const authorized = request.headers()['authorization'] === `Bearer ${SESSION}`;

    if (url.pathname === '/api/auth/token') {
      const ok =
        typeof body === 'object' &&
        body !== null &&
        (body as Record<string, unknown>).password === 'right';
      return ok
        ? route.fulfill({
            json: { ok: true, access_token: SESSION, username: 'avi', role: 'admin' },
          })
        : route.fulfill({
            status: 401,
            json: { ok: false, error: 'Invalid username or password' },
          });
    }
    if (!authorized) return route.fulfill({ status: 401, json: { ok: false } });

    switch (url.pathname) {
      case '/api/auth/me':
        return route.fulfill({ json: { ok: true, auth_enabled: true, username: 'avi' } });
      case '/api/activities':
        return route.fulfill({
          json: {
            activities: [
              {
                id: '2',
                name: 'Play Music',
                order: 2,
                deviceIds: ['amp'],
                startSequence: [],
                stopSequence: [],
              },
              {
                id: '1',
                name: 'Watch TV',
                order: 1,
                deviceIds: ['tv', 'amp'],
                startSequence: [],
                stopSequence: [],
              },
            ],
            currentId: current.activity,
            state: current.state,
          },
        });
      case '/api/inventory':
        return route.fulfill({
          json: {
            devices: [
              {
                id: 'tv',
                name: 'LG TV',
                type: 'Television',
                commands: [{ name: 'PowerOn' }, { name: 'Netflix' }],
              },
              { id: 'amp', name: 'Denon AVR', type: 'Amplifier', commands: [{ name: 'VolumeUp' }] },
            ],
          },
        });
      case '/api/activity':
        current = { activity: String((body as Record<string, unknown>).activity), state: 2 };
        for (const socket of sockets) socket.send(JSON.stringify(activityState()));
        return route.fulfill({ json: { success: true, state: 'starting' } });
      case '/api/poweroff':
        current = { activity: '-1', state: 0 };
        for (const socket of sockets) socket.send(JSON.stringify(activityState()));
        return route.fulfill({ json: { success: true, state: 'stopping' } });
      case '/api/ir-send':
        return route.fulfill({ json: { ok: true } });
      default:
        return route.fulfill({ status: 404, json: { ok: false } });
    }
  });

  await page.routeWebSocket(
    (url) => url.pathname === '/ws' && url.searchParams.get('token') === SESSION,
    (ws) => {
      sockets.push(ws);
      ws.onMessage((raw) => {
        const frame = JSON.parse(String(raw)) as Record<string, unknown>;
        if (frame.action === 'ping' || frame.type === 'ping') {
          ws.send(JSON.stringify({ type: 'pong', msgId: frame.msgId, ...current }));
        }
      });
      ws.send(
        JSON.stringify({
          type: 'snapshot',
          hub: {
            hub_name: 'Theatre Hub',
            hub_id: 'e2e',
            version: '4.0.0',
            api_version: 2,
            capabilities: ['events', 'snapshot', 'ws_auth'],
            legacy_enabled: false,
            mdns_enabled: true,
            boot_time: null,
            ir_capture: false,
            updating: false,
            update_state: 'idle',
            auth_enabled: true,
            uptime_sec: 1,
          },
          activity_state: { ...activityState(), type: 'activity_state' },
          bt_status: null,
          rf_status: null,
          mqtt_status: null,
          config: { files: {} },
          seq: ++seq,
          ts: 1,
        }),
      );
    },
  );

  return { calls };
}

test.use({ viewport: { width: 390, height: 844 } });

test('signs in, starts an activity and sends a key', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/');

  // The Hub refuses the app: the sign-in card replaces the screen.
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible({ timeout: 20_000 });
  await page.getByLabel('User name').fill('avi');
  await page.getByLabel('Password', { exact: true }).fill('wrong');
  await page.getByRole('button', { name: 'Sign in' }).click();
  await expect(page.getByText('Wrong user name or password.')).toBeVisible();

  await page.getByLabel('Password', { exact: true }).fill('right');
  await page.getByRole('button', { name: 'Sign in' }).click();

  // Signed in: the Remote tab lists the activities in Display Order.
  await expect(page.getByRole('heading', { name: 'Choose an activity' })).toBeVisible({
    timeout: 15_000,
  });
  const rows = page.getByRole('list', { name: 'Choose an activity' }).getByRole('listitem');
  await expect(rows).toHaveText([/Watch TV/, /Play Music/]);

  await page.getByText('Watch TV').click();
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible();
  expect(hub.calls).toContainEqual({
    method: 'POST',
    path: '/api/activity',
    body: { activity: '1' },
  });

  // The running activity's devices, in its order, with their commands as keys.
  await expect(page.getByRole('heading', { name: 'LG TV' })).toBeVisible();
  await expect(page.getByRole('heading', { name: 'Denon AVR' })).toBeVisible();
  await page.getByRole('button', { name: 'Netflix' }).click();
  await expect
    .poll(() => hub.calls.find((call) => call.path === '/api/ir-send')?.body)
    .toEqual({ deviceId: 'tv', command: 'Netflix', live: true });

  // The session is kept: a reload goes straight to the remote.
  await page.reload();
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible({ timeout: 15_000 });

  await page.getByRole('button', { name: 'Turn off' }).click();
  await expect(page.getByRole('heading', { name: 'Choose an activity' })).toBeVisible();

  // Sign out from Settings: the card comes back.
  await page.getByRole('link', { name: 'Settings' }).click();
  await expect(page.getByText('Signed in as avi')).toBeVisible();
  await page.getByRole('button', { name: 'Sign out' }).click();
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible({ timeout: 20_000 });
  expect(hub.calls.some((call) => call.path === '/api/auth/logout')).toBe(true);
});
