import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';
import { activityState, completed } from './fake-hub.ts';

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
  let socket: WebSocketRoute | null = null;
  let current = activityState('-1', 0);
  let seq = 10;

  function finish(activity: string) {
    current = activityState(activity, activity === '-1' ? 0 : 2);
    for (const event of [current, completed(activity)]) {
      socket?.send(JSON.stringify({ ...event, seq: ++seq }));
    }
  }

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
        return route.fulfill({
          json: {
            ok: true,
            auth_enabled: true,
            authenticated: true,
            role: 'admin',
            username: 'avi',
          },
        });
      case '/api/auth/logout':
        return route.fulfill({ json: { ok: true } });
      case '/api/activities':
        return route.fulfill({
          json: {
            activities: [
              {
                id: '1',
                name: 'Watch TV',
                order: 1,
                deviceIds: ['tv', 'amp'],
                startSequence: [],
                stopSequence: [],
              },
              {
                id: '2',
                name: 'Play Music',
                order: 2,
                deviceIds: ['amp'],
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
                commands: [{ name: 'PowerOn' }, { name: 'Select' }],
              },
              { id: 'amp', name: 'Denon AVR', type: 'Amplifier', commands: [{ name: 'VolumeUp' }] },
            ],
          },
        });
      case '/api/activity-start':
        finish(String((body as Record<string, unknown>).activity));
        return route.fulfill({ json: { success: true, state: 'starting' } });
      case '/api/activity-stop':
        finish('-1');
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
      socket = ws;
      ws.onMessage((raw) => {
        const frame = JSON.parse(String(raw)) as Record<string, unknown>;
        if (frame.action === 'ping' || frame.type === 'ping') {
          ws.send(
            JSON.stringify({
              type: 'pong',
              msgId: frame.msgId,
              activity: current.activity,
              state: current.state,
            }),
          );
        }
      });
      ws.send(
        JSON.stringify({
          type: 'snapshot',
          hub: {
            hub_name: 'Demo Hub',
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
          activity_state: current,
          sleep_timer: null,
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
  await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible({
    timeout: 15_000,
  });
  const cards = page.getByRole('list', { name: 'Activities' });
  const rows = cards.getByRole('listitem');
  await expect(rows).toHaveText([/Watch TV/, /Play Music/]);

  await cards.getByRole('button', { name: /Watch TV/ }).click();
  await expect(page.getByRole('heading', { name: 'Watch TV', exact: true })).toBeVisible();
  expect(hub.calls).toContainEqual({
    method: 'POST',
    path: '/api/activity-start',
    body: { activity: '1' },
  });

  // The running activity's devices, in its order, with their commands as keys.
  await expect(page.getByText('LG TV, Denon AVR')).toBeVisible();
  await page.getByRole('group', { name: 'Keypad' }).getByRole('button', { name: 'OK' }).click();
  await expect
    .poll(() => hub.calls.find((call) => call.path === '/api/ir-send')?.body)
    .toEqual({ deviceId: 'tv', command: 'Select', live: true });

  // The session is kept: a reload goes straight to the remote.
  await page.reload();
  await expect(page.getByRole('heading', { name: 'Watch TV', exact: true })).toBeVisible({
    timeout: 15_000,
  });

  await page.getByRole('button', { name: 'Power Off' }).click();
  await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();

  // Sign out from Settings: the card comes back.
  await page.getByRole('link', { name: 'Settings' }).click();
  await expect(page.getByText('Signed in as avi')).toBeVisible();
  await page.getByRole('link', { name: /Users and access/ }).click();
  await page.getByRole('button', { name: 'Sign out' }).click();
  await page
    .getByRole('dialog', { name: 'Sign out?' })
    .getByRole('button', { name: 'Sign out' })
    .click();
  await expect(page.getByRole('heading', { name: 'Sign in' })).toBeVisible({ timeout: 20_000 });
  await expect.poll(() => hub.calls.some((call) => call.path === '/api/auth/logout')).toBe(true);
  // Reopening the remote must restore its state without replaying a command.
  expect(hub.calls.filter((call) => call.path === '/api/activity-start')).toHaveLength(1);
  expect(hub.calls.filter((call) => call.path === '/api/ir-send')).toHaveLength(1);
});
