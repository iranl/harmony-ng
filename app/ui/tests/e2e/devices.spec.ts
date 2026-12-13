import { expect, test, type Page } from '@playwright/test';

interface Device {
  id: string;
  name: string;
  type: string;
  manufacturer?: string;
  model?: string;
  icon?: string;
  hideInDevicesTab?: boolean;
  commands: { name: string; keyCode: string }[];
}

const command = (name: string) => ({ name, keyCode: '0000 006d ...' });

/** `GET /api/inventory` (docs/API.md 3.1), placeholder names only. */
const inventory: readonly Device[] = [
  {
    id: '2001',
    name: 'TV',
    manufacturer: 'Example',
    model: 'Panel-1',
    type: 'Television',
    icon: 'tv',
    commands: [command('PowerOn'), command('PowerOff'), command('Input HDMI 1')],
  },
  {
    id: '2002',
    name: 'Media Player',
    manufacturer: 'Example',
    model: 'Stream-1',
    type: 'BT',
    commands: [{ name: 'PowerToggle', keyCode: 'HID:KEY_POWER' }],
  },
  {
    id: '2003',
    name: 'Projector',
    type: 'Projector',
    hideInDevicesTab: true,
    commands: [command('PowerToggle')],
  },
  { id: '2005', name: 'Lamp', type: 'HomeAssistant', icon: 'light', commands: [command('Toggle')] },
];

/** The first frame of the socket (docs/API.md 10.14), with the TV's state (13.5). */
const snapshot = {
  type: 'snapshot',
  hub: { hub_name: 'Test Hub', hub_id: 'test', version: '4.0.0', api_version: 2, capabilities: [] },
  activity_state: null,
  bt_status: null,
  rf_status: null,
  mqtt_status: null,
  device_state: [
    {
      device: '2001',
      source: 'ha',
      available: true,
      power: 'on',
      input: 'HDMI 1',
      volume: 0.35,
      since: 1762387000,
      age: 4,
    },
  ],
  config: { files: { devices: 1762387000 } },
  seq: 42,
  ts: 1762387200,
};

interface FakeHub {
  /** The bodies of the commands the app sent (docs/API.md 5.1). */
  readonly sent: unknown[];
  /** The bodies of the commands the app saved (docs/API.md 3.5). */
  readonly saved: unknown[];
  /** How many times the app read the inventory. */
  readonly reads: () => number;
  /** Pushes a frame on the open socket. */
  push(frame: object): void;
}

/**
 * A Hub with sign-in off whose socket opens with the snapshot (and its device states), serving
 * `devices` as its inventory and accepting every command.
 */
async function fakeHub(page: Page, devices: () => readonly Device[]): Promise<FakeHub> {
  const sent: unknown[] = [];
  const saved: unknown[] = [];
  let reads = 0;
  let socket: { send(message: string): void } | null = null;
  await page.routeWebSocket('**/ws', (ws) => {
    socket = ws;
    ws.send(JSON.stringify(snapshot));
  });
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/settings', (route) =>
    route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: false } }),
  );
  await page.route('**/api/inventory', (route) => {
    reads += 1;
    return route.fulfill({ json: { devices: devices() } });
  });
  await page.route('**/api/ir-send', (route) => {
    sent.push(route.request().postDataJSON());
    return route.fulfill({ json: { ok: true } });
  });
  await page.route('**/api/command-save', (route) => {
    saved.push(route.request().postDataJSON());
    return route.fulfill({ json: { ok: true, commandId: 'c_9' } });
  });
  return {
    sent,
    saved,
    reads: () => reads,
    push: (frame) => socket!.send(JSON.stringify(frame)),
  };
}

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'expanded', width: 1440, height: 900 },
] as const;

for (const layout of layouts) {
  test.describe(`${layout.name} Devices tab`, () => {
    test.use({ viewport: { width: layout.width, height: layout.height } });

    test('lists the devices and sends a command found by the search', async ({ page }) => {
      const hub = await fakeHub(page, () => inventory);
      await page.goto('/#/devices');

      const list = page.getByRole('list', { name: 'Devices' });
      await expect(list.getByRole('link')).toHaveText([
        /TV.*On · HDMI 1 · Example Panel-1 · 3 commands.*IR/,
        /Media Player.*Example Stream-1 · 1 command.*Bluetooth/,
        /Lamp.*1 command.*Home Assistant/,
      ]);
      await expect(list.getByText('Projector')).toHaveCount(0);

      await page.getByRole('searchbox', { name: 'Search devices and commands' }).fill('hdmi');
      await page
        .getByRole('list', { name: 'Commands' })
        .getByRole('button', { name: /Input HDMI 1/ })
        .click();

      await expect(page.getByText('Sent Input HDMI 1 to TV')).toBeVisible();
      expect(hub.sent).toEqual([{ deviceId: '2001', command: 'Input HDMI 1', live: true }]);
      await expect(page).toHaveURL(/#\/devices$/);
    });

    test('opens a device, sends its commands and power, and goes back', async ({ page }) => {
      const hub = await fakeHub(page, () => inventory);
      await page.goto('/#/devices');

      await page.getByRole('link', { name: /^TV/ }).click();
      await expect(page.getByRole('heading', { name: 'TV' })).toBeVisible();
      await expect(page.getByRole('list', { name: 'Device state' })).toHaveText(
        /On.*HDMI 1.*Vol 35/,
      );

      await page.getByRole('tab', { name: 'Commands (3)' }).click();
      await expect(page).toHaveURL(/#\/devices\/2001\/commands$/);
      await page.getByRole('searchbox', { name: 'Search commands' }).fill('on');
      await page.getByRole('button', { name: /^PowerOn/ }).click();
      await expect(page.getByText('Sent PowerOn to TV')).toBeVisible();

      await page.getByRole('button', { name: 'Power', exact: true }).click();
      await page.getByRole('menuitem', { name: 'Turn off' }).click();
      await expect(page.getByText('Sent PowerOff to TV')).toBeVisible();
      expect(hub.sent).toEqual([
        { deviceId: '2001', command: 'PowerOn', live: true },
        { deviceId: '2001', command: 'PowerOff', live: true },
      ]);

      await page.reload();
      await expect(page.getByRole('tab', { name: 'Commands (3)' })).toHaveAttribute(
        'aria-selected',
        'true',
      );

      await page.getByRole('button', { name: 'Back' }).click();
      await expect(page).toHaveURL(/#\/devices$/);
      await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
    });

    test('sets a hold behaviour and adds a sequence as an administrator', async ({ page }) => {
      const hub = await fakeHub(page, () => inventory);
      await page.goto('/#/devices/2001/commands');

      await page.getByRole('button', { name: 'Edit PowerOff' }).click();
      const behaviour = page.getByRole('dialog', { name: 'Edit hold behavior: PowerOff' });
      await behaviour.getByRole('radio', { name: /Fire once/ }).check();
      await behaviour.getByRole('button', { name: 'Save' }).click();
      await expect(behaviour).toBeHidden();

      await page.getByRole('button', { name: 'New sequence' }).click();
      const sequence = page.getByRole('dialog', { name: 'New sequence' });
      await sequence.getByLabel('Command name').fill('Movie');
      await sequence.getByRole('button', { name: 'Add wait' }).click();
      await sequence.getByRole('button', { name: 'Save', exact: true }).click();
      await expect(sequence).toBeHidden();

      expect(hub.saved).toEqual([
        { deviceId: '2001', name: 'PowerOff', commandClass: 'fire_once' },
        {
          deviceId: '2001',
          name: 'Movie',
          transport: 'macro',
          commandClass: 'auto',
          macroSteps: [
            { type: 'command', command: 'PowerOn' },
            { type: 'delay', delay: 500 },
          ],
        },
      ]);
      // Each save reads the list again, for the command as the Hub now stores it.
      await expect.poll(hub.reads).toBe(3);
    });
  });
}

test('says so when every device is hidden from the tab', async ({ page }) => {
  await fakeHub(page, () =>
    inventory.map((device: Device) => ({ ...device, hideInDevicesTab: true })),
  );
  await page.goto('/#/devices');

  await expect(page.getByText(/All devices are hidden from this tab/)).toBeVisible();
});

test('reads the list again when the Hub changes its devices', async ({ page }) => {
  let devices: readonly Device[] = inventory;
  const hub = await fakeHub(page, () => devices);
  await page.goto('/#/devices');
  await expect(page.getByRole('link', { name: /^Lamp/ })).toBeVisible();

  devices = inventory.filter((device: Device) => device.id !== '2005');
  hub.push({ type: 'config_changed', seq: 43, ts: 1762387300, files: ['devices'] });

  await expect(page.getByRole('link', { name: /^Lamp/ })).toHaveCount(0);
  expect(hub.reads()).toBe(2);
});
