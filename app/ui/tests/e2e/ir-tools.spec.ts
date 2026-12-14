import { gzipSync } from 'node:zlib';
import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';
import { pngBytes, tarFile } from '../../src/test/fixtures/icon-archive.ts';

/** `GET /api/inventory` (docs/API.md 3.1), placeholder names only. */
const devices = [
  {
    id: '2001',
    name: 'TV',
    type: 'Television',
    commands: [
      { name: 'PowerOn' },
      { name: 'PowerOff' },
      { name: 'Input HDMI 1' },
      { name: 'Movie', transport: 'macro', macroSteps: [] },
    ],
  },
  { id: '2002', name: 'Amplifier', type: 'IR', commands: [{ name: 'VolumeUp' }] },
];

/** Every frame the tests may push on the socket; `seq` is added in order. */
interface Hub {
  /** `POST` bodies by route, in order. */
  readonly posts: Record<string, unknown[]>;
  push(frame: object): void;
  /** What `GET /api/usb-storage` answers next. */
  usb: object;
}

/** A Hub with sign-in off, its socket and the routes these tools call. */
async function fakeHub(page: Page): Promise<Hub> {
  const posts: Record<string, unknown[]> = {};
  let socket: WebSocketRoute | null = null;
  let seq = 1;
  const hub: Hub = {
    posts,
    push: (frame) => socket?.send(JSON.stringify({ ...frame, seq: (seq += 1) })),
    usb: { ok: true, mode: 'flash', disks: [], busy: false, message: '' },
  };
  const record = (path: string, body: unknown) => (posts[path] ??= []).push(body);

  // Anything else the screens ask is missing on this Hub.
  await page.route('**/api/**', (route) => route.fulfill({ status: 404, json: { ok: false } }));
  await page.route('**/health', (route) => route.fulfill({ json: { status: 'ok' } }));
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/ir-send', async (route) => {
    record('ir-send', route.request().postDataJSON());
    await route.fulfill({ json: { ok: true } });
  });
  await page.route('**/api/ir-capture', async (route) => {
    const body = route.request().postDataJSON() as { enabled: boolean };
    record('ir-capture', body);
    await route.fulfill({ json: { ok: true, ir_capture: body.enabled } });
    hub.push({ type: 'ir_capture', ts: 2, ir_capture: body.enabled });
  });
  await page.route('**/api/usb-storage', async (route) => {
    if (route.request().method() === 'POST') {
      record('usb-storage', route.request().postDataJSON());
      return route.fulfill({ status: 202, json: { ok: true, status: 'running' } });
    }
    return route.fulfill({ json: hub.usb });
  });
  await page.routeWebSocket('**/ws', (ws) => {
    socket = ws;
    ws.send(
      JSON.stringify({
        type: 'snapshot',
        hub: {
          hub_name: 'Test Hub',
          hub_id: 'hub-1',
          version: '4.0.0',
          api_version: 2,
          capabilities: ['events', 'snapshot', 'ir_capture'],
          auth_enabled: false,
          ir_capture: false,
        },
        activity_state: null,
        bt_status: null,
        rf_status: null,
        mqtt_status: null,
        config: { files: {} },
        seq,
        ts: 1,
      }),
    );
  });
  return hub;
}

const sentCommands = (hub: Hub) =>
  (hub.posts['ir-send'] ?? []).map((body) => (body as { command: string }).command);

test('the IR lab sends the ticked commands of a device in order', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/devices');

  await page
    .getByRole('list', { name: 'Tools' })
    .getByRole('link', { name: /IR lab/ })
    .click();
  await expect(page.getByRole('heading', { name: 'IR lab' })).toBeVisible();
  const commands = page.getByRole('group', { name: 'Commands to send' });
  // Sequences only send the other commands again: they are not offered.
  await expect(commands.getByRole('checkbox')).toHaveCount(3);
  await commands.getByRole('checkbox', { name: 'PowerOff' }).uncheck();
  await page.getByRole('spinbutton', { name: 'Gap between commands (ms)' }).fill('100');
  await page.getByRole('button', { name: 'Send 2 commands' }).click();

  await expect(page.getByText('Finished: all 2 commands')).toBeVisible();
  expect(sentCommands(hub)).toEqual(['PowerOn', 'Input HDMI 1']);
  expect(hub.posts['ir-send']?.[0]).toEqual({ deviceId: '2001', command: 'PowerOn', live: true });
});

test('Send all stops at once and shows how far it went', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/devices/2001/commands');

  await page.getByRole('button', { name: 'Send all' }).click();
  const sheet = page.getByRole('dialog', { name: 'Send all: TV' });
  await sheet.getByRole('spinbutton', { name: 'Gap between commands (ms)' }).fill('10000');
  await sheet.getByRole('button', { name: 'Send 3 commands' }).click();
  await expect(sheet.getByText('Sending PowerOff (1 of 3 done)')).toBeVisible();
  await expect(sheet.getByRole('progressbar', { name: 'Commands sent' })).toBeVisible();
  await sheet.getByRole('button', { name: 'Stop' }).click();

  await expect(sheet.getByText('Stopped after 1 of 3')).toBeVisible();
  expect(sentCommands(hub)).toEqual(['PowerOn']);
});

test('the capture monitor lists the presses and turns the mode off when left', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/devices/tools/capture');

  await page.getByRole('button', { name: 'Start' }).click();
  await expect(page.getByText('On', { exact: true })).toBeVisible();
  hub.push({
    type: 'ir_received',
    ts: 3,
    modulation: 37700,
    timings: [4537, -4518, 505, -505, 505, -55833],
  });
  await expect(page.getByText('Signal 1')).toBeVisible();
  await expect(page.getByText('37.7 kHz carrier · 6 timings · 66.4 ms')).toBeVisible();

  await page.getByRole('button', { name: 'Back' }).click();

  await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
  await expect.poll(() => hub.posts['ir-capture']).toEqual([{ enabled: true }, { enabled: false }]);
});

test('USB storage scans for a stick and sets it up after the warning', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/system');

  await expect(page.getByText("On the Hub's flash")).toBeVisible();
  await page.getByRole('button', { name: 'Scan' }).click();
  hub.usb = {
    ok: true,
    mode: 'flash',
    disks: [{ device: '/dev/sda', size_kb: 7800000 }],
    busy: false,
    message: '',
  };
  await page
    .getByRole('dialog', { name: 'Look for USB sticks?' })
    .getByRole('button', {
      name: 'Scan',
    })
    .click();
  await page.getByRole('button', { name: 'Set up' }).click();
  await page
    .getByRole('alertdialog', { name: /Erase \/dev\/sda/ })
    .getByRole('button', { name: 'Set up' })
    .click();

  await expect
    .poll(() => hub.posts['usb-storage'])
    .toEqual([{ action: 'scan' }, { action: 'setup', device: '/dev/sda', confirm: true }]);
});

test.describe('a wrapped app', () => {
  test('keeps the icon pack on the device, and clears it', async ({ page }) => {
    const origin = 'http://192.168.1.20:8089';
    await page.addInitScript((url) => {
      // What Tauri puts on its webview's window (services/platform.ts), and a Hub chosen before.
      Object.assign(window, { __TAURI_INTERNALS__: {} });
      localStorage.setItem(
        'harmony-ng.hubs.saved',
        JSON.stringify([{ id: 'hub-1', name: 'Test Hub', url }]),
      );
      localStorage.setItem('harmony-ng.hubs.active', 'hub-1');
    }, origin);
    await page.route(`${origin}/**`, (route) =>
      route.fulfill({
        status: 404,
        headers: { 'Access-Control-Allow-Origin': '*' },
        json: { ok: false },
      }),
    );
    await page.route(`${origin}/api/auth/me`, (route) =>
      route.fulfill({
        headers: { 'Access-Control-Allow-Origin': '*' },
        json: { ok: true, auth_enabled: false, authenticated: false },
      }),
    );
    const icons = ['tv.png', 'receiver.png', 'gamepad.png'];
    const archive = gzipSync(tarFile(icons.map((name) => ({ name, data: pngBytes(name) }))));
    await page.route(`${origin}/api/icons/archive`, (route) =>
      route.fulfill({
        headers: { 'Access-Control-Allow-Origin': '*', 'Content-Type': 'application/gzip' },
        body: archive,
      }),
    );
    await page.goto('/#/settings/app');

    await expect(page.getByText('None kept: the icons come from the Hub')).toBeVisible();
    await page.getByRole('button', { name: 'Sync from the Hub' }).click();
    await expect(page.getByText('3 icons kept: they show without the Hub')).toBeVisible();

    // Kept on the device: still there after a restart of the app.
    await page.reload();
    await expect(page.getByText('3 icons kept: they show without the Hub')).toBeVisible();
    await page.getByRole('button', { name: 'Clear' }).click();
    await expect(page.getByText('None kept: the icons come from the Hub')).toBeVisible();
  });
});
