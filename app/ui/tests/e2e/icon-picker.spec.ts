import { expect, test, type Page } from '@playwright/test';

/** A 1×1 PNG: the Hub's images and the file the user picks. */
const PNG = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==',
  'base64',
);

/** `GET /api/inventory` (docs/API.md 3.1), placeholder names only. */
const devices = [
  { id: '2001', name: 'TV', type: 'IR', icon: 'tv', commands: [{ name: 'PowerOn' }] },
];

const snapshot = {
  type: 'snapshot',
  hub: { hub_name: 'Test Hub', hub_id: 'test', version: '4.0.0', api_version: 2, capabilities: [] },
  activity_state: null,
  bt_status: null,
  rf_status: null,
  mqtt_status: null,
  config: { files: { devices: 1762387000 } },
  seq: 1,
  ts: 1762387200,
};

interface FakeHub {
  /** What the app sent, in order: `[method path, body]`. */
  readonly calls: [string, unknown][];
}

/**
 * A Hub with sign-in off (the app is an administrator) that holds two stock icons and one
 * uploaded icon (docs/API.md 1.8), and stores the device saves it is sent.
 */
async function fakeHub(page: Page): Promise<FakeHub> {
  const calls: [string, unknown][] = [];
  let custom = ['custom_kodi.png'];
  await page.routeWebSocket('**/ws', (ws) => ws.send(JSON.stringify(snapshot)));
  await page.route('**/api/**', (route) => route.fulfill({ status: 404, json: { ok: false } }));
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/device-save', (route) => {
    calls.push(['POST /api/device-save', route.request().postDataJSON()]);
    return route.fulfill({ json: { ok: true, deviceId: '2001' } });
  });
  await page.route('**/api/icons', (route) =>
    route.fulfill({ json: ['tv.png', 'bulb_on.png', ...custom] }),
  );
  await page.route('**/api/custom-icons*', async (route) => {
    const request = route.request();
    if (request.method() === 'POST') {
      const body = request.postDataJSON() as { name: string };
      calls.push(['POST /api/custom-icons', body]);
      const filename = `custom_${body.name}.png`;
      custom = [...custom, filename];
      return route.fulfill({
        json: { ok: true, filename, url: `/assets/icons/${filename}`, size: 90 },
      });
    }
    if (request.method() === 'DELETE') {
      const filename = new URL(request.url()).searchParams.get('filename')!;
      calls.push(['DELETE /api/custom-icons', filename]);
      custom = custom.filter((each) => each !== filename);
      return route.fulfill({ json: { ok: true, deleted: filename } });
    }
    const icons = custom.map((filename) => ({
      filename,
      url: `/assets/icons/${filename}`,
      size: 90,
      id: filename.replace(/\.png$/, ''),
    }));
    return route.fulfill({ json: { ok: true, icons } });
  });
  await page.route('**/assets/icons/*.png', (route) =>
    route.fulfill({ contentType: 'image/png', body: PNG }),
  );
  return { calls };
}

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'expanded', width: 1440, height: 900 },
] as const;

for (const layout of layouts) {
  test.describe(`${layout.name} icon picker`, () => {
    test.use({ viewport: { width: layout.width, height: layout.height } });

    test('finds a stock icon by category and search, and saves it as its file', async ({
      page,
    }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/2001/settings');

      await page.getByRole('button', { name: /^Icon/ }).click();
      const sheet = page.getByRole('dialog', { name: 'Icon' });
      const icons = sheet.getByRole('radiogroup', { name: 'Icon' });
      await expect(icons.getByRole('radio', { name: 'TV / display' })).toBeChecked();
      // The Hub's own icon for the TV is the app's "TV / display": offered once.
      await expect(sheet.getByRole('radio', { name: /tv\.png/ })).toHaveCount(0);

      await sheet.getByRole('button', { name: 'Home', exact: true }).click();
      await sheet.getByRole('searchbox', { name: 'Search icons' }).fill('bulb');
      await expect(sheet.getByText(/^\d+ icons?$/)).not.toHaveText('0 icons');
      await icons.getByText('Light Bulb (On)', { exact: true }).click();

      await expect(sheet).toBeHidden();
      await page.getByRole('button', { name: 'Save' }).click();
      await expect(page.getByText('Device settings saved.')).toBeVisible();
      expect(hub.calls).toEqual([
        ['POST /api/device-save', { deviceId: '2001', icon: 'bulb_on.png' }],
      ]);
    });

    test('uploads a custom icon from a file, picks it, and deletes another', async ({ page }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/devices/2001/settings');

      await page.getByRole('button', { name: /^Icon/ }).click();
      const sheet = page.getByRole('dialog', { name: 'Icon' });
      await sheet.getByRole('button', { name: 'Custom', exact: true }).click();
      await expect(sheet.getByRole('radio', { name: /^Kodi / })).toBeVisible();

      await sheet.getByRole('button', { name: 'Delete Kodi' }).click();
      await page.getByRole('alertdialog').getByRole('button', { name: 'Delete' }).click();
      await expect(sheet.getByRole('radio', { name: /^Kodi / })).toHaveCount(0);

      await sheet.getByText('Add your own icon').click();
      await sheet.locator('input[type="file"]').setInputFiles({
        name: 'Living Lamp.png',
        mimeType: 'image/png',
        buffer: PNG,
      });
      await expect(sheet.getByRole('img', { name: 'Preview' })).toBeVisible();
      await expect(sheet.getByRole('textbox', { name: 'Icon name' })).toHaveValue('living_lamp');
      await sheet.getByRole('button', { name: 'Upload and send to the remotes' }).click();

      await expect(sheet).toBeHidden();
      await expect(page.getByRole('button', { name: /^Icon/ })).toContainText('Living lamp');
      expect(hub.calls.map(([call]) => call)).toEqual([
        'DELETE /api/custom-icons',
        'POST /api/custom-icons',
      ]);
      expect(hub.calls[1][1]).toMatchObject({ name: 'living_lamp' });
    });
  });
}
