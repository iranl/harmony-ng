import { expect, test, type Locator, type Page } from '@playwright/test';

interface Device {
  id: string;
  name: string;
  type: string;
  [setting: string]: unknown;
  commands: { name: string; keyCode: string }[];
}

const command = (name: string) => ({ name, keyCode: '0000 006d ...' });

/** `GET /api/inventory` (docs/API.md 3.1), placeholder names and addresses only. */
const inventory: readonly Device[] = [
  {
    id: '2001',
    name: 'TV',
    manufacturer: 'Example',
    model: 'Panel-1',
    type: 'Television',
    icon: 'tv',
    controlPort: 7,
    interDeviceDelay: 500,
    interKeyDelay: 100,
    holdInterKeyDelay: 200,
    powerOnDelay: 1500,
    powerOnSequence: [],
    powerOffSequence: [],
    commands: [command('PowerOn'), command('PowerOff'), command('Input HDMI 1')],
  },
  {
    id: '2002',
    name: 'Media Player',
    type: 'BT',
    bdaddr: 'AA:BB:CC:DD:EE:FF',
    btAutoReconnect: 1,
    commands: [{ name: 'PowerToggle', keyCode: 'HID:KEY_POWER' }],
  },
  { id: '2003', name: 'Projector', type: 'Projector', commands: [command('PowerToggle')] },
];

/** `GET /api/bt-status` (docs/API.md 6.1): the Media Player's host and another paired one. */
const btStatus = {
  ok: true,
  running: true,
  state: 'connected',
  connected: true,
  pairing: false,
  hosts: [
    { addr: 'AA:BB:CC:DD:EE:01', name: 'Television', connected: false, paired: true },
    { addr: 'AA:BB:CC:DD:EE:FF', name: 'Media Player', connected: true, paired: true },
  ],
};

/** The first frame of the socket (docs/API.md 10.14). */
const snapshot = {
  type: 'snapshot',
  hub: { hub_name: 'Test Hub', hub_id: 'test', version: '4.0.0', api_version: 2, capabilities: [] },
  activity_state: null,
  bt_status: null,
  rf_status: null,
  mqtt_status: null,
  config: { files: { devices: 1762387000 } },
  seq: 42,
  ts: 1762387200,
};

/** An activity that starts the TV: the Hub refuses to delete the TV while it does (3.3). */
const tvUsers = [
  { type: 'activity', id: '1001', name: 'Watch TV', fields: ['deviceIds', 'startSequence'] },
  { type: 'bt_remote_map', count: 2 },
];

interface FakeHub {
  /** What the app posted, in order: `[path, body]`. */
  readonly posts: [string, unknown][];
  /** How many times the app read the inventory. */
  readonly reads: () => number;
}

/**
 * A Hub with sign-in off, so the app is an administrator, that stores the device saves and
 * deletes it is sent (docs/API.md 3.2, 3.3) and links Bluetooth hosts (6.5).
 */
async function fakeHub(page: Page): Promise<FakeHub> {
  let devices = inventory.map((device) => ({ ...device }));
  const posts: [string, unknown][] = [];
  let reads = 0;
  await page.routeWebSocket('**/ws', (ws) => ws.send(JSON.stringify(snapshot)));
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
    return route.fulfill({ json: { devices } });
  });
  await page.route('**/api/bt-status', (route) => route.fulfill({ json: btStatus }));
  await page.route('**/api/device-save', (route) => {
    const { deviceId, ...changes } = route.request().postDataJSON() as { deviceId: string };
    posts.push(['device-save', { deviceId, ...changes }]);
    devices = devices.map((device) =>
      device.id === deviceId ? { ...device, ...changes } : device,
    );
    return route.fulfill({ json: { ok: true, deviceId } });
  });
  await page.route('**/api/device-delete', (route) => {
    const { deviceId } = route.request().postDataJSON() as { deviceId: string };
    posts.push(['device-delete', { deviceId }]);
    if (deviceId === '2001') {
      return route.fulfill({
        status: 409,
        json: { ok: false, error: 'Device is in use', users: tvUsers },
      });
    }
    devices = devices.filter((device) => device.id !== deviceId);
    return route.fulfill({ json: { ok: true } });
  });
  await page.route('**/api/bt-link-device', (route) => {
    const { deviceId, bdaddr } = route.request().postDataJSON() as Record<string, string>;
    posts.push(['bt-link-device', { deviceId, bdaddr }]);
    devices = devices.map((device) => (device.id === deviceId ? { ...device, bdaddr } : device));
    return route.fulfill({ json: { ok: true } });
  });
  return { posts, reads: () => reads };
}

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'expanded', width: 1440, height: 900 },
] as const;

for (const layout of layouts) {
  test.describe(`${layout.name} device settings`, () => {
    test.use({ viewport: { width: layout.width, height: layout.height } });

    test('opens from the device page, saves only the changes and shows what the Hub stored', async ({
      page,
    }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/2001');

      // The wheel in the top bar, or the named link under the tabs of an expanded window.
      const role = layout.name === 'expanded' ? 'link' : 'button';
      await page.getByRole(role, { name: 'Device settings' }).click();
      await expect(page).toHaveURL(/#\/devices\/2001\/settings$/);
      await expect(page.getByRole('heading', { name: 'Device settings' })).toBeVisible();
      const save = page.getByRole('button', { name: 'Save' });
      await expect(save).toBeDisabled();

      await page.getByRole('textbox', { name: 'Name' }).fill('Living TV');
      await page.getByRole('radio', { name: /Discrete/ }).check();
      await page.getByRole('spinbutton', { name: 'Between commands (ms)' }).fill('150');
      await page.getByRole('spinbutton', { name: 'Between commands (ms)' }).blur();
      await save.click();

      await expect(page.getByText('Device settings saved.')).toBeVisible();
      expect(hub.posts).toEqual([
        [
          'device-save',
          {
            deviceId: '2001',
            name: 'Living TV',
            interKeyDelay: 150,
            powerOnSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOn' }],
            powerOffSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOff' }],
          },
        ],
      ]);
      await expect.poll(hub.reads).toBe(2);
      await expect(save).toBeDisabled();

      await page.reload();
      await expect(page.getByRole('textbox', { name: 'Name' })).toHaveValue('Living TV');
      await expect(page.getByRole('radio', { name: /Discrete/ })).toBeChecked();
    });

    test('adds an input with the command that selects it, and saves the list', async ({ page }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/2001/settings');
      const inputs = page.getByRole('region', { name: 'Inputs' });
      await inputs.getByRole('button', { name: 'Add input' }).click();
      const row = inputs.getByRole('group', { name: 'Input 1' });
      await row.getByRole('textbox', { name: 'Input name' }).fill('HDMI 1');
      await row.getByRole('combobox', { name: 'Command' }).selectOption('Input HDMI 1');
      await page.getByRole('button', { name: 'Save' }).click();

      await expect(page.getByText('Device settings saved.')).toBeVisible();
      expect(hub.posts).toEqual([
        [
          'device-save',
          { deviceId: '2001', inputs: [{ name: 'HDMI 1', command: 'Input HDMI 1' }] },
        ],
      ]);
      await expect(row.getByRole('textbox', { name: 'Input name' })).toHaveValue('HDMI 1');
    });

    test('the problem takes the width the Save bar leaves', async ({ page }) => {
      await fakeHub(page);
      await page.goto('/#/devices/2001/settings');
      const name = page.getByRole('textbox', { name: 'Name' });
      const bar = page.locator('.save-bar');
      const box = async (locator: Locator) => (await locator.boundingBox())!;

      await name.fill('');
      const [outer, problem, actions] = [
        await box(bar),
        await box(bar.locator('.problem')),
        await box(bar.locator('.actions')),
      ];
      expect(problem.x).toBeCloseTo(outer.x, 0);
      expect(problem.x + problem.width + 16).toBeCloseTo(actions.x, 0);
    });

    test('asks before leaving with unsaved changes', async ({ page }) => {
      await fakeHub(page);
      await page.goto('/#/devices/2001/settings');

      await page.getByRole('switch', { name: /Hide on the remote/ }).click();
      await page.getByRole('button', { name: 'Back' }).click();
      const dialog = page.getByRole('alertdialog', { name: 'Discard changes?' });
      await dialog.getByRole('button', { name: 'Keep editing' }).click();
      await expect(page).toHaveURL(/#\/devices\/2001\/settings$/);

      await page.getByRole('button', { name: 'Back' }).click();
      await dialog.getByRole('button', { name: 'Discard' }).click();
      await expect(page).toHaveURL(/#\/devices\/2001$/);
    });

    test('lists what still uses a device, then deletes one that nothing uses', async ({ page }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/2001/settings');

      await page.getByRole('button', { name: 'Delete device' }).click();
      await page
        .getByRole('alertdialog', { name: 'Delete TV?' })
        .getByRole('button', { name: 'Delete' })
        .click();
      const inUse = page.getByRole('alertdialog', { name: 'TV is still in use' });
      await expect(inUse.getByRole('link')).toHaveText([
        'Activity Watch TV: device list, turn-on steps',
        'Bluetooth remote: 2 keys',
      ]);
      await inUse.getByRole('link', { name: /Activity Watch TV/ }).click();
      await expect(page).toHaveURL(/#\/activities\/1001\/edit$/);

      await page.goto('/#/devices/2003/settings');
      await page.getByRole('button', { name: 'Delete device' }).click();
      await page
        .getByRole('alertdialog', { name: 'Delete Projector?' })
        .getByRole('button', { name: 'Delete' })
        .click();

      await expect(page).toHaveURL(/#\/devices$/);
      await expect(page.getByText('Projector deleted.')).toBeVisible();
      await expect(page.getByRole('list', { name: 'Devices' }).getByText('Projector')).toHaveCount(
        0,
      );
      expect(hub.posts).toEqual([
        ['device-delete', { deviceId: '2001' }],
        ['device-delete', { deviceId: '2003' }],
      ]);
    });

    test('links a Bluetooth device to another host at once, and saves when it reconnects', async ({
      page,
    }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/2002/settings');

      await expect(page.getByText('AA:BB:CC:DD:EE:FF · Connected')).toBeVisible();
      await page
        .getByRole('combobox', { name: 'Link to a paired host' })
        .selectOption('Television');
      await page.getByRole('button', { name: 'Link', exact: true }).click();
      await expect(page.getByText('AA:BB:CC:DD:EE:01 · Paired')).toBeVisible();

      await page.getByRole('combobox', { name: 'Reconnect after' }).selectOption('2001:PowerOn');
      await page.getByRole('button', { name: 'Save' }).click();
      await expect(page.getByText('Device settings saved.')).toBeVisible();

      expect(hub.posts).toEqual([
        ['bt-link-device', { deviceId: '2002', bdaddr: 'AA:BB:CC:DD:EE:01' }],
        [
          'device-save',
          { deviceId: '2002', btTriggerDeviceId: '2001', btTriggerCommandName: 'PowerOn' },
        ],
      ]);
    });
  });
}
