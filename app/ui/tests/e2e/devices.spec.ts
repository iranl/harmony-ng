import AxeBuilder from '@axe-core/playwright';
import { expect, test, type Page } from '@playwright/test';
import { btScriptCodeFixture, btScriptFramesFixture } from '../../src/test/fixtures/btScript.ts';
import { lgPowerPronto } from '../../src/test/fixtures/pastedCodes.ts';

interface Device {
  id: string;
  name: string;
  type: string;
  manufacturer?: string;
  model?: string;
  icon?: string;
  hideInDevicesTab?: boolean;
  hideOnRemote?: boolean;
  pressMinRepeats?: number;
  transports?: string[];
  plugin?: string;
  config?: Record<string, unknown>;
  commands: {
    name: string;
    keyCode: string;
    id?: string;
    transport?: string;
    irKeyCode?: string;
    irWhen?: string;
  }[];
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
    pressMinRepeats: 2,
    commands: [command('PowerOn'), command('PowerOff'), command('Input HDMI 1')],
  },
  {
    id: '2002',
    name: 'Media Player',
    manufacturer: 'Example',
    model: 'Stream-1',
    type: 'BT',
    commands: [
      { name: 'PowerToggle', keyCode: 'HID:KEY_POWER' },
      { name: 'Connect', keyCode: 'HID:00:0000' },
    ],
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
  /** The bodies of the commands the app deleted (3.7). */
  readonly deleted: unknown[];
  /** How many times the app read the inventory. */
  readonly reads: () => number;
  /** Pushes a frame on the open socket. */
  push(frame: object): void;
  /** The `bt_key` and `bt_text` frames the app sent, each acknowledged. */
  keys: Record<string, unknown>[];
  /** The bodies of `POST /api/device-mqtt-test`. */
  pulses: unknown[];
  /** The bodies of `POST /api/device-save` and `POST /api/device-net-test`. */
  deviceSaves: unknown[];
  netTests: unknown[];
}

/**
 * A Hub with sign-in off whose socket opens with the snapshot (and its device states), serving
 * `devices` as its inventory and accepting every command.
 */
async function fakeHub(page: Page, devices: () => readonly Device[]): Promise<FakeHub> {
  const sent: unknown[] = [];
  const saved: unknown[] = [];
  const deleted: unknown[] = [];
  let reads = 0;
  const keys: Record<string, unknown>[] = [];
  const pulses: unknown[] = [];
  const deviceSaves: unknown[] = [];
  const netTests: unknown[] = [];
  let socket: { send(message: string): void } | null = null;
  await page.routeWebSocket('**/ws', (ws) => {
    socket = ws;
    ws.send(JSON.stringify(snapshot));
    ws.onMessage((message) => {
      const frame = JSON.parse(String(message)) as Record<string, unknown> & {
        action?: string;
        msgId?: number;
      };
      if (frame.action !== 'bt_key' && frame.action !== 'bt_text') return;
      keys.push(frame);
      ws.send(JSON.stringify({ type: 'ack', action: frame.action, ok: true, msgId: frame.msgId }));
    });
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
  await page.route('**/api/commands-batch', (route) => {
    const batch = route.request().postDataJSON() as { commands: unknown[] };
    saved.push(batch);
    return route.fulfill({ json: { ok: true, count: batch.commands.length } });
  });
  await page.route('**/api/device-mqtt-test', (route) => {
    pulses.push(route.request().postDataJSON());
    return route.fulfill({
      json: { ok: true, pulseMs: 1000, topic: 'harmony/hub/button/Plug/PowerOn' },
    });
  });
  await page.route('**/api/device-save', (route) => {
    deviceSaves.push(route.request().postDataJSON());
    return route.fulfill({ json: { ok: true } });
  });
  await page.route('**/api/device-net-test', (route) => {
    netTests.push(route.request().postDataJSON());
    return route.fulfill({ json: { ok: true, status: 200, response: '{"done":true}' } });
  });
  await page.route('**/api/command-delete', (route) => {
    deleted.push(route.request().postDataJSON());
    return route.fulfill({ json: { ok: true } });
  });
  return {
    sent,
    saved,
    deleted,
    reads: () => reads,
    push: (frame) => socket!.send(JSON.stringify(frame)),
    keys,
    pulses,
    deviceSaves,
    netTests,
  };
}

for (const width of [320, 360, 393]) {
  test(`keeps the names of devices with pills readable at ${width} px`, async ({ page }) => {
    await page.setViewportSize({ width, height: 800 });
    const player: Device = {
      id: '2006',
      name: 'Player in the bedroom',
      manufacturer: 'Example',
      model: 'Player 19 and later',
      type: 'Combined',
      transports: ['bt', 'ir', 'http'],
      hideOnRemote: true,
      commands: [command('PowerToggle')],
    };
    await fakeHub(page, () => [...inventory, player]);
    await page.goto('/#/devices');

    const row = page.getByRole('link', { name: /Player in the bedroom/ });
    const name = (await row.getByText('Player in the bedroom', { exact: true }).boundingBox())!;
    const pill = (await row.getByText('Hidden on remote').boundingBox())!;
    await expect(row).toContainText('Bluetooth · IR · Network');
    expect(name.width).toBeGreaterThan(100);
    expect(pill.y).toBeGreaterThan(name.y + name.height);
    expect(pill.x + pill.width).toBeLessThanOrEqual(width);
    expect(pill.x).toBeCloseTo(name.x, 0);

    // One pill can leave a name too little room as well.
    const onePill = page.getByRole('link', { name: /Media Player/ });
    const shortName = (await onePill.getByText('Media Player', { exact: true }).boundingBox())!;
    expect(shortName.width).toBeGreaterThan(100);
  });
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
        /Media Player.*Example Stream-1 · 2 commands.*Bluetooth/,
        /Lamp.*1 command.*Home Assistant/,
        /Hidden devices \(1\)/,
      ]);
      await expect(list.getByText('Projector')).toHaveCount(0);
      // Every chevron in line, the device rows' own and that of the last row.
      const centres = await list.locator('.row-chevron, .chevron').evaluateAll((chevrons) =>
        chevrons.map((chevron) => {
          const { left, right } = chevron.getBoundingClientRect();
          const { paddingLeft, paddingRight } = getComputedStyle(chevron);
          return (left + parseFloat(paddingLeft) + right - parseFloat(paddingRight)) / 2;
        }),
      );
      expect(centres).toHaveLength(4);
      for (const centre of centres) expect(centre).toBeCloseTo(centres[0], 0);

      await page.getByRole('searchbox', { name: 'Search devices and commands' }).fill('hdmi');
      await page
        .getByRole('list', { name: 'Commands' })
        .getByRole('button', { name: /Input HDMI 1/ })
        .click();

      await expect(page.getByText('Sent Input HDMI 1 to TV')).toBeVisible();
      expect(hub.sent).toEqual([{ deviceId: '2001', command: 'Input HDMI 1', live: true }]);
      await expect(page).toHaveURL(/#\/devices$/);
    });

    test('leads to a hidden device and its settings, and back', async ({ page }) => {
      await fakeHub(page, () => inventory);
      await page.goto('/#/devices');

      await page.getByRole('link', { name: 'Hidden devices (1)' }).click();
      await expect(page).toHaveURL(/#\/devices\/hidden$/);
      await expect(page.getByRole('heading', { name: 'Hidden devices' })).toBeVisible();
      const list = page.getByRole('list', { name: 'Hidden devices' });
      await expect(list.getByRole('link')).toHaveText([/Projector.*1 command.*IR/]);

      await list.getByRole('link', { name: /Projector/ }).click();
      await expect(page).toHaveURL(/#\/devices\/2003$/);
      await page
        .getByRole('button', { name: 'Device settings' })
        .or(page.getByRole('link', { name: 'Device settings' }))
        .click();
      await expect(page.getByRole('switch', { name: /Hide in Devices/ })).toBeChecked();

      for (const address of [/2003$/, /hidden$/, /devices$/]) {
        await page.getByRole('banner').getByRole('button', { name: 'Back' }).click();
        await expect(page).toHaveURL(address);
      }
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

    test('edits, tests and deletes a command, and adds a sequence, as an administrator', async ({
      page,
    }) => {
      const hub = await fakeHub(page, () => inventory);
      await page.goto('/#/devices/2001/commands');

      await page.getByRole('button', { name: 'Edit PowerOff' }).click();
      const editor = page.getByRole('dialog', { name: 'Edit PowerOff' });
      await editor.getByRole('radio', { name: 'Keycode' }).check();
      await editor.getByLabel('Infrared code').fill('G:NEC1:(4)()():3');
      await editor.getByRole('button', { name: 'Test' }).click();
      await expect(editor.getByRole('status')).toHaveText('Code sent.');
      await editor.getByLabel('Emitter port').selectOption({ label: 'Blaster 1' });
      await editor.getByRole('radio', { name: /Fire once/ }).check();
      await editor.getByRole('button', { name: 'Save' }).click();
      await expect(editor).toBeHidden();
      // The snackbar lies over the last rows of a phone's screen until it is closed.
      await page.getByRole('status').filter({ hasText: 'Command saved.' }).waitFor();
      await page.getByRole('button', { name: 'Close' }).click();

      await page.getByRole('button', { name: 'Edit Input HDMI 1' }).click();
      await page
        .getByRole('dialog', { name: 'Edit Input HDMI 1' })
        .getByRole('button', { name: 'Delete' })
        .click();
      await page
        .getByRole('alertdialog', { name: 'Delete Input HDMI 1?' })
        .getByRole('button', { name: 'Delete' })
        .click();
      await expect(page.getByText('Command deleted.')).toBeVisible();

      await page.getByRole('button', { name: 'New sequence' }).click();
      const sequence = page.getByRole('dialog', { name: 'New sequence' });
      await sequence.getByLabel('Command name').fill('Movie');
      await sequence.getByRole('button', { name: 'Add wait' }).click();
      await sequence.getByRole('button', { name: 'Save', exact: true }).click();
      await expect(sequence).toBeHidden();

      // The test sends the code as typed, on the device's port (7) and its press repeats.
      expect(hub.sent).toEqual([{ pronto: 'G:NEC1:(4)()():3', port: 7, repeats: 2 }]);
      expect(hub.saved).toEqual([
        {
          deviceId: '2001',
          name: 'PowerOff',
          raw: 'G:NEC1:(4)()():3',
          repeats: 3,
          port: 2,
          commandClass: 'fire_once',
          oldName: 'PowerOff',
        },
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
      expect(hub.deleted).toEqual([{ deviceId: '2001', command: 'Input HDMI 1' }]);
      // Each change reads the list again, for the commands as the Hub now stores them.
      await expect.poll(hub.reads).toBe(4);
    });

    test('marks the Bluetooth link commands locked and keeps them', async ({ page }) => {
      await fakeHub(page, () => inventory);
      await page.goto('/#/devices/2002/commands');

      await expect(page.getByRole('button', { name: /^Connect/ })).toHaveText(/Connect\s+Locked/);
      await page.getByRole('button', { name: 'Edit Connect' }).click();
      const editor = page.getByRole('dialog', { name: 'Edit Connect' });
      await expect(editor.getByText(/cannot be renamed or deleted/)).toBeVisible();
      await expect(editor.getByLabel('Command name')).not.toBeEditable();
      await expect(editor.getByRole('button', { name: 'Delete' })).toHaveCount(0);
    });
  });
}

test('says so when every device is hidden from the tab', async ({ page }) => {
  await fakeHub(page, () =>
    inventory.map((device: Device) => ({ ...device, hideInDevicesTab: true })),
  );
  await page.goto('/#/devices');

  await expect(page.getByText(/All devices are hidden from this tab/)).toBeVisible();
  await page.getByRole('link', { name: 'Hidden devices (4)' }).click();
  await expect(page.getByRole('list', { name: 'Hidden devices' }).getByRole('link')).toHaveCount(4);
});

test('filters a device of several hundred commands at once', async ({ page }) => {
  const many: Device = {
    id: '2010',
    name: 'Receiver',
    type: 'IR',
    commands: Array.from({ length: 600 }, (_, index) => command(`Preset ${index + 1}`)),
  };
  await fakeHub(page, () => [many]);
  await page.goto('/#/devices/2010/commands');

  const search = page.getByRole('searchbox', { name: 'Search commands' });
  await expect(search).toHaveAccessibleDescription('600 commands');
  const started = Date.now();
  await search.fill('preset 42');
  const rows = page
    .getByRole('list', { name: 'Commands' })
    .getByRole('button', { name: /^Preset/ });
  await expect(rows).toHaveText([
    /^\s*Preset 42\s*$/,
    /^\s*Preset 420\s*$/,
    /^\s*Preset 421\s*$/,
    /^\s*Preset 422\s*$/,
    /^\s*Preset 423\s*$/,
    /^\s*Preset 424\s*$/,
    /^\s*Preset 425\s*$/,
    /^\s*Preset 426\s*$/,
    /^\s*Preset 427\s*$/,
    /^\s*Preset 428\s*$/,
    /^\s*Preset 429\s*$/,
  ]);
  await expect(search).toHaveAccessibleDescription('11 of 600 commands');
  // A search answers while typing: well under a second, even on a slow runner.
  expect(Date.now() - started).toBeLessThan(1000);
});

test('edits a combined device’s command on the transport picked', async ({ page }) => {
  const av: Device = {
    id: '2020',
    name: 'Receiver',
    type: 'Combined',
    transports: ['ir', 'bt'],
    commands: [
      { id: 'c_1', name: 'Home', transport: 'ir', keyCode: 'G:NEC1:(1)()():3' },
      { id: 'c_2', name: 'Home', transport: 'bt', keyCode: 'HID:0C:0223' },
      { id: 'c_3', name: 'PowerOn', transport: 'ir', keyCode: 'G:NEC1:(2)()():3' },
    ],
  };
  const hub = await fakeHub(page, () => [av]);
  await page.goto('/#/devices/2020/commands');

  await page
    .getByRole('group', { name: 'Transport' })
    .getByRole('button', { name: 'Bluetooth' })
    .click();
  const rows = page.getByRole('list', { name: 'Commands' }).getByRole('button', { name: /^Home/ });
  await expect(rows).toHaveText([/Home\s+Bluetooth/]);
  await page.getByRole('button', { name: 'Edit Home' }).click();
  const editor = page.getByRole('dialog', { name: 'Edit Home' });
  await expect(editor.getByLabel('Bluetooth HID code')).toHaveValue('HID:0C:0223');
  await editor.getByLabel('Bluetooth HID code').fill('HID:0C:0040');
  await editor.getByRole('button', { name: 'Save' }).click();
  await expect(editor).toBeHidden();

  expect(hub.saved).toEqual([
    {
      deviceId: '2020',
      name: 'Home',
      raw: 'HID:0C:0040',
      commandClass: 'auto',
      oldName: 'Home',
      commandId: 'c_2',
      transport: 'bt',
    },
  ]);
});

test('lets a Pronto code that goes out once per press repeat (issue #1022)', async ({ page }) => {
  const receiver: Device = {
    id: '2040',
    name: 'Receiver',
    type: 'IR',
    commands: [{ name: 'PowerToggle', keyCode: '0000 0068 0002 0000 0156 00AB 0015 05DC' }],
  };
  const hub = await fakeHub(page, () => [receiver]);
  await page.goto('/#/devices/2040/commands');

  await page.getByRole('button', { name: 'Edit PowerToggle' }).click();
  const editor = page.getByRole('dialog', { name: 'Edit PowerToggle' });
  await expect(editor.getByRole('spinbutton', { name: 'Repeats' })).toBeDisabled();
  await expect(editor.getByText(/a press sends it once/)).toBeVisible();
  await editor.getByRole('button', { name: 'Let it repeat' }).click();
  await expect(editor.getByRole('spinbutton', { name: 'Repeats' })).toBeEnabled();
  expect(hub.saved).toEqual([]);

  await editor.getByRole('button', { name: 'Save' }).click();
  await expect(editor).toBeHidden();
  expect(hub.saved).toEqual([
    expect.objectContaining({ raw: '0000 0068 0000 0002 0156 00AB 0015 05DC' }),
  ]);
});

test('lights the IR badge of a plugin command whose alternative is on, and tests it', async ({
  page,
}) => {
  const smartTv: Device = {
    id: '2030',
    name: 'Smart TV',
    type: 'plugin:lgtv',
    plugin: 'lgtv',
    config: { useIr: true },
    commands: [
      {
        name: 'HDMI 1',
        keyCode: 'PLUGIN:lgtv:hdmi1',
        irKeyCode: 'G:NEC1:(1)()():3',
        irWhen: 'useIr',
      },
    ],
  };
  const hub = await fakeHub(page, () => [smartTv]);
  await page.goto('/#/devices/2030/commands');

  await expect(page.getByRole('button', { name: /^HDMI 1/ })).toHaveText(
    /HDMI 1\s+Sent as infrared: useIr is on\s+IR/,
  );
  await page.getByRole('button', { name: 'Edit HDMI 1' }).click();
  await page
    .getByRole('dialog', { name: 'Edit HDMI 1' })
    .getByRole('button', { name: 'Test infrared' })
    .click();
  await expect(page.getByRole('dialog', { name: 'Edit HDMI 1' }).getByRole('status')).toHaveText(
    'Code sent.',
  );
  expect(hub.sent).toEqual([{ pronto: 'G:NEC1:(1)()():3', port: 7 }]);
});

test('adds a Bluetooth key and an MQTT command from the creators', async ({ page }) => {
  const plug: Device = { id: '2050', name: 'Plug', type: 'MQTT', commands: [] };
  const hub = await fakeHub(page, () => [...inventory, plug]);
  await page.goto('/#/devices/2002/commands');

  await page.getByRole('link', { name: 'Add command' }).click();
  await expect(page).toHaveURL(/#\/devices\/2002\/commands\/add\/bt$/);
  await page.getByRole('searchbox', { name: 'Filter keys' }).fill('volumeup');
  await page.getByRole('button', { name: 'Test VolumeUp on the host' }).click();
  // This Hub pushes no bt_status: the page cannot say whether the host is connected.
  await expect(page.getByRole('status').filter({ hasText: 'Key handed to the Hub' })).toBeVisible();
  await page.getByRole('button', { name: 'Add VolumeUp' }).click();
  await expect(page.getByText('VolumeUp added.')).toBeVisible();
  // No host address on the device: no target, so the Hub taps the key on the host of its last
  // target (any connected host if none was chosen).
  expect(hub.keys).toEqual([
    expect.objectContaining({ action: 'bt_key', key: 'HID:0C:00E9', keyAction: 'tap' }),
  ]);
  expect(hub.keys[0]).not.toHaveProperty('target');

  await page.goto('/#/devices/2050/commands/add/mqtt');
  await page.getByRole('button', { name: 'PowerOn' }).click();
  await page.getByRole('button', { name: 'Test publish' }).click();
  await expect(page.getByText('Published on harmony/hub/button/Plug/PowerOn.')).toBeVisible();
  await page.getByRole('button', { name: 'Save' }).click();
  await expect(page.getByText('PowerOn added.')).toBeVisible();

  expect(hub.pulses).toEqual([
    { deviceId: '2050', device: 'Plug', command: 'PowerOn', pulseMs: 1000 },
  ]);
  expect(hub.saved).toEqual([
    { deviceId: '2002', name: 'VolumeUp', raw: 'HID:0C:00E9' },
    { deviceId: '2050', name: 'PowerOn', raw: 'G:MQTT:PowerOn' },
  ]);
});

for (const locale of ['en-US', 'fr-FR', 'de-DE']) {
  test.describe(`${locale} infrared creators on a 360 px phone`, () => {
    test.use({ locale, viewport: { width: 360, height: 800 } });

    test('cut no word of their tabs', async ({ page }) => {
      await fakeHub(page, () => inventory);
      await page.goto('/#/devices/2001/commands/add/ir');
      const tabs = page.getByRole('main').getByRole('tab');
      await expect(tabs).toHaveCount(4);

      const cut = await tabs.evaluateAll((all) =>
        all.flatMap((tab) => {
          const text = document.createTreeWalker(tab, NodeFilter.SHOW_TEXT).nextNode() as Text;
          return [...text.data.matchAll(/[^\s-]+/g)].flatMap(({ 0: word, index }) => {
            const range = document.createRange();
            range.setStart(text, index);
            range.setEnd(text, index + word.length);
            return range.getClientRects().length > 1 ? [word] : [];
          });
        }),
      );
      expect(cut).toEqual([]);
    });
  });
}

test('previews a pasted list of codes, then imports the ones picked', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 844 });
  const hub = await fakeHub(page, () => inventory);
  await page.goto('/#/devices/2001/commands/add/ir');
  await page.getByRole('tab', { name: 'Paste code' }).click();
  await page.getByLabel('What to paste').selectOption('A list of commands');
  await page
    .getByLabel('Commands, one per line')
    .fill(`Discrete On: ${lgPowerPronto}\nNetflix 0x20DF6A95\nPlay Sony 0xA90\nwords only`);
  await page.getByRole('button', { name: 'Preview' }).click();

  const list = page.getByRole('list', { name: 'Commands of the pasted list' });
  await expect(list.getByRole('listitem')).toHaveCount(4);
  await expect(list.getByRole('listitem').nth(2)).toContainText('Unknown protocol');
  await expect(list.getByRole('listitem').nth(3)).toContainText('No code the app can read');
  await expect(list.getByRole('checkbox', { name: 'Play' })).toBeDisabled();
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(390);
  const { violations } = await new AxeBuilder({ page }).analyze();
  expect(violations).toEqual([]);

  await list.getByRole('checkbox', { name: 'Netflix' }).uncheck();
  expect(hub.saved).toEqual([]);
  await page.getByRole('button', { name: 'Import selected (1)' }).click();
  await expect(page.getByText('1 command added.')).toBeVisible();
  expect(hub.saved).toEqual([
    { deviceId: '2001', commands: [{ name: 'Discrete On', raw: lgPowerPronto }] },
  ]);
});

test('tests a Bluetooth script from the custom code, then saves it', async ({ page }) => {
  const hub = await fakeHub(page, () => inventory);
  await page.goto('/#/devices/2002/commands/add/bt');
  await page.getByRole('tab', { name: 'Custom code' }).click();
  await page.getByRole('textbox', { name: 'Command name' }).fill('News');
  await page.getByLabel('HID code or script').fill(btScriptCodeFixture);
  await page.getByRole('button', { name: 'Test', exact: true }).click();

  await expect(page.getByRole('status').filter({ hasText: 'Macro finished' })).toBeVisible();
  // No host address on the device: no target, so the Hub types on the host of its last target
  // (any connected host if none was chosen).
  expect(hub.keys.map(({ action, text }) => ({ action, text }))).toEqual(btScriptFramesFixture);
  expect(hub.keys[0]).not.toHaveProperty('target');
  await page.getByRole('button', { name: 'Save' }).click();
  await expect(page.getByText('News added.')).toBeVisible();
  expect(hub.saved).toEqual([{ deviceId: '2002', name: 'News', raw: btScriptCodeFixture }]);
});

test('saves an HTTP device’s connection and a command, and runs it', async ({ page }) => {
  const lights: Device = { id: '2070', name: 'Lights', type: 'HTTP', commands: [] };
  const hub = await fakeHub(page, () => [...inventory, lights]);
  await page.goto('/#/devices/2070/commands');
  await page.getByRole('link', { name: 'Add command' }).click();

  const connection = page.getByRole('form', { name: 'Connection' });
  await connection.getByLabel('Host or IP address').fill('hue.lan');
  await connection.getByRole('button', { name: 'Test connection' }).click();
  await expect(connection.getByRole('status')).toHaveText(
    'Test passed. · HTTP 200 · {"done":true}',
  );

  const command = page.getByRole('form', { name: 'New command' });
  await command.getByLabel('Command name').fill('Scene');
  await command.getByLabel('Path').fill('/scene');
  await command.getByRole('button', { name: 'Save and test' }).click();
  await expect(command.getByRole('status')).toHaveText(/Test passed/);

  expect(hub.deviceSaves).toEqual([
    {
      deviceId: '2070',
      netHost: 'hue.lan',
      netPort: 0,
      netTls: false,
      netTlsVerify: 'verify',
      netTimeoutMs: 3000,
      httpHeaders: [],
      httpAuthType: 'none',
      httpUser: '',
    },
  ]);
  expect(hub.saved).toEqual([
    {
      deviceId: '2070',
      name: 'Scene',
      commandClass: 'auto',
      httpMethod: 'GET',
      httpPath: '/scene',
      httpBody: '',
      httpContentType: '',
      httpHeaders: [],
    },
  ]);
  expect(hub.netTests).toEqual([{ id: '2070' }, { id: '2070', command: 'Scene' }]);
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
