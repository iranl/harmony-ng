import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';

/**
 * Settings, Bluetooth and the Bluetooth remote against a Hub with sign-in off (docs/API.md 6):
 * its answers follow the Hub's contract with placeholder names and addresses, and its socket
 * pushes `bt_status` events as hub_daemon does.
 */
type Json = Record<string, unknown>;

const appleTv = {
  addr: 'AA:BB:CC:DD:EE:01',
  name: 'Living room TV',
  connected: true,
  paired: true,
  cid: 2,
  profile: 'keyboard',
  pages: ['keyboard', 'media', 'mouse'],
  paired_pages: ['keyboard', 'media', 'mouse'],
};

function btStatus(extra: Json = {}): Json {
  return {
    backend: 'btstack',
    pid: 2968,
    state: 'standby',
    target: '00:00:00:00:00:00',
    remote: { connected: false, addr: '00:00:00:00:00:00' },
    host: { connected: true, addr: appleTv.addr, name: appleTv.name, pairing: false },
    pin: { state: 'none', addr: '', name: '', reason: null },
    hosts: [appleTv],
    ok: true,
    running: true,
    connected: true,
    pairing: false,
    ...extra,
  };
}

const inventory = {
  devices: [
    {
      id: '3001',
      name: 'Streaming box',
      type: 'BT',
      bdaddr: appleTv.addr,
      commands: ['PowerToggle', 'DirectionUp', 'DirectionDown', 'Select', 'Back', 'Home'],
    },
    { id: '3002', name: 'Amplifier', type: 'AVReceiver', commands: ['VolumeUp', 'VolumeDown'] },
  ],
};

const activities = {
  activities: [
    {
      id: '4001',
      name: 'Watch a film',
      order: 1,
      deviceIds: ['3001', '3002'],
      startSequence: [],
      stopSequence: [],
    },
  ],
  currentId: '-1',
};

interface FakeHub {
  posts: { path: string; body: unknown }[];
  /** Pushes a `bt_status` event and makes it the answer of `GET /api/bt-status`. */
  push(status: Json): void;
  /** Pushes a key press of the Bluetooth remote, as hub_btstack posts it (docs/API.md 10.13). */
  press(button: string): void;
  remote: Json;
  map: Json;
}

async function fakeHub(page: Page): Promise<FakeHub> {
  let seq = 1;
  let socket: WebSocketRoute | null = null;
  const hub: FakeHub & { status: Json } = {
    posts: [],
    status: btStatus(),
    remote: { ...btStatus(), state: 'standby' },
    map: { remote: { name: 'Homatics B25', bdaddr: '' }, activities: {} },
    push(next) {
      hub.status = next;
      seq += 1;
      socket!.send(JSON.stringify({ type: 'bt_status', seq, ts: seq, ...next }));
    },
    press(button) {
      seq += 1;
      const event = { type: 'button', button, action: 'press', source: 'bt_remote' };
      socket!.send(JSON.stringify({ ...event, seq, ts: seq }));
    },
  };
  // The Bluetooth remote as hub_btstack moves it: a scan that finds one remote, then its pairing,
  // which also writes its address into the map file (docs/API.md 6.6).
  const found = { addr: '11:22:33:44:55:66', name: 'B25', rssi: -58, pairing: true };
  const remoteAfter: Record<string, (body: Json) => void> = {
    '/api/remote-scan': () => {
      hub.remote = { ...hub.remote, state: 'scanning', scanning: true, devices: [] };
    },
    '/api/remote-scan-stop': () => {
      hub.remote = { ...hub.remote, state: 'standby', scanning: false, devices: [found] };
    },
    '/api/remote-pair': ({ bdaddr }) => {
      hub.remote = {
        ...hub.remote,
        state: 'ready',
        bdaddr,
        remote: { connected: true, addr: bdaddr },
      };
      hub.map = { ...hub.map, remote: { name: 'Homatics B25', bdaddr } };
    },
  };
  const answers: Record<string, () => unknown> = {
    '/health': () => ({ service: 'hub_daemon', status: 'ok' }),
    '/api/auth/me': () => ({ ok: true, auth_enabled: false, authenticated: false }),
    '/api/settings': () => ({ ok: true, hub_name: 'Test Hub', dry_run: false }),
    '/api/services': () => ({
      ok: true,
      rf_enabled: true,
      rf_running: true,
      bt_enabled: true,
      bt_running: true,
    }),
    '/api/inventory': () => inventory,
    '/api/activities': () => activities,
    '/api/bt-status': () => hub.status,
    '/api/remote-status': () => hub.remote,
    '/api/remote-mapping': () => hub.map,
  };

  await page.route(/\/(health|api\/.*)$/, async (route) => {
    const request = route.request();
    const path = new URL(request.url()).pathname;
    if (request.method() === 'POST') {
      const body = request.postDataJSON() as unknown;
      hub.posts.push({ path, body });
      if (path === '/api/remote-mapping-save') hub.map = body as Json;
      remoteAfter[path]?.(body as Json);
      return route.fulfill({ json: { ok: true } });
    }
    const answer = answers[path];
    return answer ? route.fulfill({ json: answer() }) : route.fulfill({ status: 404, json: {} });
  });
  await page.routeWebSocket('**/ws', (ws) => {
    socket = ws;
    ws.send(
      JSON.stringify({
        type: 'snapshot',
        hub: { hub_name: 'Test Hub', version: '4.0.0', auth_enabled: false },
        activity_state: null,
        bt_status: { type: 'bt_status', ...hub.status },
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

test('pairs a host with a PIN, links a device to it and forgets it', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings');
  await page.getByRole('link', { name: /Bluetooth/ }).click();

  const status = page.getByRole('list', { name: 'Status' });
  await expect(status).toContainText('btstack · process 2968');
  await expect(status).toContainText('Living room TV');

  // Pairing mode for the streaming box, then the PIN the host asks for.
  const form = page.getByRole('form', { name: 'Pairing' });
  await form.getByLabel('Device to link the host to').selectOption('3001');
  await form.getByRole('button', { name: 'Start pairing' }).click();
  hub.push(btStatus({ pairing: true }));
  await expect(page.getByText(/Pairing mode is on: open the Bluetooth settings/)).toBeVisible();

  const pc = { ...appleTv, addr: 'AA:BB:CC:DD:EE:02', name: 'Office PC', connected: false };
  hub.push(
    btStatus({
      pairing: true,
      pin: { state: 'waiting', addr: pc.addr, name: pc.name, reason: null },
    }),
  );
  const sheet = page.getByRole('dialog', { name: 'Pairing code' });
  await expect(sheet).toContainText('Enter the code shown on Office PC');
  await sheet.getByLabel('Code').fill('4821');
  await sheet.getByRole('button', { name: 'Send code' }).click();
  await expect(sheet).toBeHidden();
  hub.push(btStatus({ hosts: [appleTv, { ...pc, connected: true }] }));

  const log = page.getByRole('log', { name: 'Diagnostics' });
  await expect(log).toContainText('Office PC asks for a code');
  await expect(log).toContainText('Office PC paired');
  await expect(log).not.toContainText('4821');

  // The new host gets the amplifier's keys, then goes away.
  const office = page.getByRole('list', { name: 'Office PC' });
  await office.getByLabel('Linked device').selectOption('3002');
  await expect.poll(() => hub.posts.length).toBe(3);
  await office.getByRole('button', { name: 'More for Office PC' }).click();
  await page.getByRole('menuitem', { name: 'Forget' }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Forget' }).click();
  await expect(page.getByRole('alertdialog')).toBeHidden();

  expect(hub.posts).toEqual([
    {
      path: '/api/bt-pairing',
      body: {
        enable: true,
        name: 'Harmony Keyboard',
        deviceId: '3001',
        profile: 'keyboard',
        pages: ['keyboard', 'media', 'mouse'],
      },
    },
    { path: '/api/bt-pairing-pin', body: { pin: '4821' } },
    { path: '/api/bt-link-device', body: { deviceId: '3002', bdaddr: pc.addr } },
    { path: '/api/bt-forget-host', body: { addr: pc.addr } },
  ]);
});

test('saves a BLE keyboard target only for the selected activity', async ({ page }) => {
  const hub = await fakeHub(page);
  const source = '11:22:33:44:55:66';
  hub.remote = { ...hub.remote, name: 'BLE Keyboard', bdaddr: source };
  await page.goto('/#/settings/remotes/b25');
  const activity = page.getByLabel('Activity', { exact: true });
  const target = page.getByLabel('BLE keyboard target');
  await expect(target).toHaveCount(0);
  await activity.selectOption('4001');
  await expect(target).toHaveValue('');
  await expect(target.locator('option')).toHaveCount(2);
  await target.selectOption('3001');
  await page.getByRole('button', { name: 'Save mappings' }).click();
  await expect(page.getByText('Mappings saved on the Hub.')).toBeVisible();
  expect(hub.map.keyboard).toEqual({ source, targets: { '4001': '3001' } });
  await page.reload();
  await activity.selectOption('4001');
  await expect(target).toHaveValue('3001');
  await target.selectOption('');
  await page.getByRole('button', { name: 'Save mappings' }).click();
  await expect.poll(() => hub.map.keyboard).toBeUndefined();
});

test('pairs the Bluetooth remote, maps its keys and saves the map', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/bluetooth');
  await page.getByRole('link', { name: /Bluetooth remote/ }).click();
  await expect(page).toHaveURL(/#\/settings\/remotes\/b25$/);

  // The scan finds a remote, which is paired.
  await page.getByRole('button', { name: 'Scan for remotes' }).click();
  await page.getByRole('button', { name: 'Stop the scan' }).click();
  await expect(page.getByText('1 remote found: choose it, then pair.')).toBeVisible();
  await page.getByRole('radio', { name: 'B25 · 11:22:33:44:55:66 · -58 dBm' }).check();
  await page.getByRole('button', { name: 'Pair' }).click();
  await expect(page.getByRole('list', { name: 'Remote' })).toContainText('Connected');

  // The film activity: auto-map the box, then the volume keys to the amplifier.
  await page.getByLabel('Activity', { exact: true }).selectOption('4001');
  await page.getByLabel('Device', { exact: true }).last().selectOption('3001');
  await page.getByRole('button', { name: 'Auto-map' }).click();
  const keys = page.getByRole('group', { name: 'Remote keys' });
  await expect(
    keys.getByRole('button', { name: 'Up: DirectionUp on Streaming box' }),
  ).toBeVisible();

  await keys.getByRole('button', { name: /^Volume up/ }).click();
  const sheet = page.getByRole('dialog', { name: 'Key: Volume up' });
  await sheet.getByLabel('Action').selectOption('device_cmd');
  await sheet.getByLabel('Device').selectOption('3002');
  await sheet.getByLabel('Command').selectOption('VolumeUp');
  await sheet.getByRole('button', { name: 'Apply' }).click();

  await page.getByRole('button', { name: 'Save mappings' }).click();
  await expect(page.getByText('Mappings saved on the Hub.')).toBeVisible();
  await expect(page.getByRole('button', { name: 'Save mappings' })).toBeDisabled();

  const box = (command: string) => ({ action: 'device_cmd', deviceId: '3001', command });
  expect(hub.posts).toEqual([
    { path: '/api/remote-scan', body: null },
    { path: '/api/remote-scan-stop', body: null },
    { path: '/api/remote-pair', body: { bdaddr: '11:22:33:44:55:66' } },
    {
      path: '/api/remote-mapping-save',
      body: {
        remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:66' },
        activities: {
          '4001': {
            power: box('PowerToggle'),
            up: box('DirectionUp'),
            down: box('DirectionDown'),
            select: box('Select'),
            back: box('Back'),
            home: box('Home'),
            vol_up: { action: 'device_cmd', deviceId: '3002', command: 'VolumeUp' },
          },
        },
      },
    },
  ]);
});

test('maps a key the Hub has no name for once it is pressed, and lists it again', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/b25');
  const others = page.getByRole('group', { name: 'Other keys' });
  await expect(others.getByRole('button', { name: /^Profile/ })).toBeVisible();
  await expect(others.getByRole('button', { name: /^Consumer/ })).toHaveCount(0);

  hub.press('consumer_0x00ab');
  const sheet = page.getByRole('dialog', { name: 'Key: Consumer 0x00AB' });
  await sheet.getByLabel('Action').selectOption('device_cmd');
  await sheet.getByLabel('Device').selectOption('3001');
  await sheet.getByLabel('Command').selectOption('Home');
  await sheet.getByRole('button', { name: 'Apply' }).click();
  await page.getByRole('button', { name: 'Save mappings' }).click();
  await expect(page.getByText('Mappings saved on the Hub.')).toBeVisible();
  expect(hub.map.activities).toEqual({
    '-1': { consumer_0x00ab: { action: 'device_cmd', deviceId: '3001', command: 'Home' } },
  });

  await page.reload();
  await expect(
    others.getByRole('button', { name: 'Consumer 0x00AB: Home on Streaming box' }),
  ).toBeVisible();
});

test('gives the Bluetooth remote a key layer and a key that turns it on', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/b25');

  // The film activity's own layer, asked for as the map has none: the arrows go to the
  // amplifier's menu.
  await page.getByLabel('Activity', { exact: true }).selectOption('4001');
  await page.getByRole('button', { name: 'Key layers' }).click();
  const layer = page.getByLabel('Key layer', { exact: true });
  await expect(layer).toHaveValue('');
  await layer.selectOption({ label: 'Activity layer' });
  const keys = page.getByRole('group', { name: 'Remote keys' });
  await keys.getByRole('button', { name: 'Up: as in the activity', exact: true }).click();
  let sheet = page.getByRole('dialog', { name: 'Key: Up' });
  await sheet.getByLabel('Action').selectOption('device_cmd');
  await sheet.getByLabel('Device').selectOption('3002');
  await sheet.getByLabel('Command').selectOption('VolumeUp');
  await sheet.getByRole('button', { name: 'Apply' }).click();
  await expect(keys.getByRole('button', { name: /^Up: VolumeUp on/ })).toBeVisible();

  // The key that turns it over, in the activity's own keys.
  await layer.selectOption({ label: 'Default' });
  await keys.getByRole('button', { name: /^Settings/ }).click();
  sheet = page.getByRole('dialog', { name: 'Key: Settings' });
  await sheet.getByLabel('Action').selectOption('layer_toggle');
  await sheet.getByRole('button', { name: 'Apply' }).click();
  await expect(keys.getByRole('button', { name: 'Settings: Toggle key layer' })).toBeVisible();

  await page.getByRole('button', { name: 'Save mappings' }).click();
  await expect(page.getByText('Mappings saved on the Hub.')).toBeVisible();
  expect(hub.posts.map(({ path }) => path)).toEqual(['/api/remote-mapping-save']);
  expect(hub.posts[0].body).toMatchObject({
    activities: { '4001': { settings: { action: 'layer_toggle' } } },
    layers: {
      '4001': { up: { action: 'device_cmd', deviceId: '3002', command: 'VolumeUp' } },
    },
  });
});

test('sums up the Bluetooth remote and the keyboard on the Settings list', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings');

  const row = (name: RegExp) => page.getByRole('link', { name });
  await expect(row(/^Bluetooth/)).toContainText('1 host connected · keyboard ready');
  hub.push(btStatus({ remote: { connected: true, addr: '11:22:33:44:55:66' } }));
  await expect(row(/^Remotes/)).toContainText('Bluetooth remote connected');
  hub.push(btStatus({ remote: { connected: false, addr: '11:22:33:44:55:66' }, hosts: [] }));
  await expect(row(/^Remotes/)).toContainText('Bluetooth remote paired');
  await expect(row(/^Bluetooth/)).toContainText('No host connected');
});
