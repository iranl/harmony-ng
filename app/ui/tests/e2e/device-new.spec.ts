import { expect, test, type Page } from '@playwright/test';

/** A device as the fake Hub keeps it: what the app sent, with its id and commands. */
interface Device {
  id: string;
  commands: unknown[];
  [key: string]: unknown;
}

/** An installed plugin that adds a device type (docs/PLUGINS.md), placeholder data. */
const demoTv = {
  id: 'demo-tv',
  name: 'Demo TV',
  version: '1.2.0',
  enabled: true,
  running: true,
  stopped: false,
  restarts: 0,
  compatible: true,
  device_definition: {
    device_type: 'demotv',
    display_name: 'Demo TV',
    config_fields: [{ key: 'host', label: 'Hostname / IP Address', type: 'string' }],
    default_commands: [{ name: 'PowerOn' }],
  },
  manifest: { author: 'Example' },
};

/** The template repository's index and one template (harmony-ng-plugins devices/README.md). */
const templateIndex = {
  schema: 1,
  templates: [
    {
      id: 'demo-avr',
      name: 'Demo AVR',
      manufacturer: 'Demo',
      description: 'Network control over Telnet.',
      transports: ['tcp', 'ir'],
      file: 'devices/demo-avr.json',
    },
  ],
};
const template = {
  schema: 1,
  name: 'Demo AVR',
  manufacturer: 'Demo',
  model: 'X1',
  icon: 'receiver',
  transports: {
    tcp: { label: 'Telnet', default: true, connection: { netHost: '{{host}}', netPort: 23 } },
    ir: { label: 'Infrared (learn the codes later)' },
  },
  setup: {
    message: 'Enter the receiver’s IP address.',
    fields: [{ key: 'host', label: 'IP address', type: 'string', required: true }],
  },
  commands: [{ name: 'PowerOn', transport: 'tcp', tcpPayload: 'PWON\\r' }],
};

/**
 * A Hub with sign-in off that stores the devices it is sent (docs/API.md 3.1, 3.2) and lists its
 * plugins; the template repository answers from jsDelivr. `vite preview` has neither.
 */
async function fakeHub(page: Page) {
  const devices: Device[] = [{ id: '1', name: 'TV', type: 'IR', commands: [] }];
  const saves: Record<string, unknown>[] = [];
  const commands: Record<string, unknown>[] = [];
  await page.routeWebSocket('**/ws', () => undefined);
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/settings', (route) =>
    route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: false } }),
  );
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/plugins', (route) =>
    route.fulfill({ json: { ok: true, plugins: [demoTv] } }),
  );
  await page.route('**/api/ha-bridge', (route) =>
    route.fulfill({
      json: {
        ok: true,
        connected: false,
        instance: null,
        name: null,
        since: null,
        devices: 0,
        notExported: 0,
      },
    }),
  );
  await page.route('**/api/device-save', (route) => {
    const body = route.request().postDataJSON() as { commands?: unknown[] } & Record<
      string,
      unknown
    >;
    saves.push(body);
    const id = String(devices.length + 1);
    devices.push({ ...body, id, commands: body.commands ?? [] });
    return route.fulfill({ json: { ok: true, deviceId: id, id } });
  });
  await page.route('**/api/command-save', (route) => {
    const body = route.request().postDataJSON() as { deviceId: string; name: string; raw: string };
    commands.push(body);
    const { deviceId, name, raw } = body;
    devices.find(({ id }) => id === deviceId)?.commands.push({ name, raw, keyCode: raw });
    return route.fulfill({ json: { ok: true, commandId: `c_${commands.length}` } });
  });
  await page.route('https://cdn.jsdelivr.net/gh/Harmony-NG/harmony-ng-plugins@main/**', (route) => {
    const file = new URL(route.request().url()).pathname.replace(/^.*@main\//, '');
    if (file === 'devices/index.json') return route.fulfill({ json: templateIndex });
    if (file === 'devices/demo-avr.json') return route.fulfill({ json: template });
    return route.fulfill({ status: 404, body: 'not found' });
  });
  return { saves, commands };
}

/** Fills a device of a type in, up to its creation. */
async function createDevice(page: Page, kind: RegExp): Promise<void> {
  await page.getByRole('button', { name: kind }).click();
  await page.getByRole('textbox', { name: 'Name', exact: true }).fill('Living TV');
  await page.getByRole('textbox', { name: 'Manufacturer' }).fill('LG');
  await page.getByRole('textbox', { name: 'Model' }).fill('C2');
  await page.getByRole('button', { name: 'Next: Icon' }).click();
  await page.getByRole('button', { name: 'Create device' }).click();
}

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'expanded', width: 1440, height: 900 },
] as const;

for (const layout of layouts) {
  test.describe(`${layout.name} new device`, () => {
    test.use({ viewport: { width: layout.width, height: layout.height } });

    test('creates an infrared device from the Devices tab, then adds commands to it', async ({
      page,
    }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices');

      await page.getByRole('button', { name: 'Add device' }).click();
      await expect(page).toHaveURL(/#\/devices\/new$/);
      await page.getByRole('button', { name: /^Infrared/ }).click();

      await page.getByRole('textbox', { name: 'Name', exact: true }).fill('Living TV');
      await page.getByRole('button', { name: 'Next: Icon' }).click();
      await expect(page.getByText('Give the manufacturer.')).toBeVisible();
      await page.getByRole('textbox', { name: 'Manufacturer' }).fill('LG');
      await page.getByRole('textbox', { name: 'Model' }).fill('C2');
      await page.getByRole('button', { name: 'Next: Icon' }).click();
      await page.getByText('TV / display').click();
      await page.getByRole('button', { name: 'Create device' }).click();

      // The device exists: the last step has its own address, and a reload stays on it.
      await expect(page).toHaveURL(/#\/devices\/new\/type\/commands\/2$/);
      await expect(page.getByRole('heading', { name: 'Add to Living TV' })).toBeFocused();
      await page.reload();
      await expect(page.getByText('Step 4 of 4')).toBeVisible();
      await expect(page.getByRole('button', { name: 'Icon', exact: true })).toBeDisabled();

      await page.getByRole('button', { name: /^Paste a code/ }).click();
      await expect(page).toHaveURL(/#\/devices\/2\/commands\/add\/ir\/paste$/);
      for (const [name, code] of [
        ['PowerOn', 'G:NEC1:(4)()(8):3'],
        ['Mute', 'G:NEC1:(4)()(9):3'],
      ]) {
        await page.getByRole('textbox', { name: 'Command name' }).fill(name);
        await page.getByRole('textbox', { name: 'Code' }).fill(code);
        await page.getByRole('button', { name: 'Save' }).click();
        await expect(page.getByText(`${name} added.`)).toBeVisible();
      }
      await page.getByRole('button', { name: 'Done' }).click();
      await expect(page).toHaveURL(/#\/devices\/2\/commands$/);
      await expect(page.getByRole('button', { name: /^Mute/ })).toBeVisible();
      expect(hub.commands.map(({ deviceId, name }) => [deviceId, name])).toEqual([
        ['2', 'PowerOn'],
        ['2', 'Mute'],
      ]);
      expect(hub.saves).toEqual([
        { name: 'Living TV', manufacturer: 'LG', model: 'C2', icon: 'tv', type: 'IR' },
      ]);

      // The wizard replaced itself: Back goes to the list.
      await page.getByRole('banner').getByRole('button', { name: 'Back' }).click();
      await expect(page).toHaveURL(/#\/devices$/);
      await expect(page.getByRole('link', { name: /^Living TV/ })).toBeVisible();
    });

    test('leaves the commands for later, on the Commands tab', async ({ page }) => {
      await fakeHub(page);
      await page.goto('/#/devices');
      await page.getByRole('button', { name: 'Add device' }).click();
      await createDevice(page, /^HTTP/);

      await expect(page.getByRole('button', { name: /^Add HTTP commands/ })).toBeVisible();
      await page.getByRole('button', { name: 'Later' }).click();
      await expect(page).toHaveURL(/#\/devices\/2\/commands$/);
      await expect(page.getByRole('link', { name: 'Add command' })).toBeVisible();
      await page.goBack();
      await expect(page).toHaveURL(/#\/devices$/);
    });

    test('keeps three steps for a type that brings its commands', async ({ page }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/new');
      await createDevice(page, /^MQTT/);

      await expect(page).toHaveURL(/#\/devices\/2$/);
      expect(hub.saves).toHaveLength(1);
    });

    test('creates a device from a template', async ({ page }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/new');

      await page.getByRole('button', { name: /^From a template/ }).click();
      await page.getByRole('searchbox', { name: 'Search templates' }).fill('demo');
      await page.getByRole('button', { name: /^Demo AVR/ }).click();

      await expect(page.getByText('Enter the receiver’s IP address.')).toBeVisible();
      await page.getByRole('textbox', { name: 'IP address (required)' }).fill('10.0.0.5');
      await page.getByRole('button', { name: 'Create device' }).click();

      await expect(page).toHaveURL(/#\/devices\/2$/);
      expect(hub.saves).toEqual([
        expect.objectContaining({
          name: 'Demo AVR',
          type: 'Combined',
          transports: ['tcp'],
          tcp: { netHost: '10.0.0.5', netPort: 23 },
        }),
      ]);
    });

    test('creates a device of a plugin’s type from its card’s address', async ({ page }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/new/plugin/demo-tv');

      await expect(page.getByRole('textbox', { name: 'Name', exact: true })).toHaveValue('Demo TV');
      await page.getByRole('textbox', { name: 'Hostname / IP Address' }).fill('10.0.0.9');
      await page.getByRole('button', { name: 'Next: Icon' }).click();
      await page.getByRole('button', { name: 'Create device' }).click();

      await expect(page).toHaveURL(/#\/devices\/2$/);
      expect(hub.saves).toEqual([
        expect.objectContaining({
          type: 'plugin:demo-tv',
          manufacturer: 'Example',
          model: 'demotv',
          config: { host: '10.0.0.9' },
        }),
      ]);
    });
  });
}
