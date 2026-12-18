import { expect, test, type Page } from '@playwright/test';
import { activityState, fakeHub } from './fake-hub.ts';

const host = 'AA:BB:CC:DD:EE:01';

/** Watch TV running with its Bluetooth streaming box, on the remote's given mode. */
async function openMode(page: Page, mode: 'Keyboard' | 'Touchpad') {
  const hub = await fakeHub(page, activityState('1001', 2), { bluetooth: true });
  await page.goto('/#/remote');
  await page.getByRole('tab', { name: mode }).click();
  await expect(page.getByText('Target: Streaming Box')).toBeVisible();
  return hub;
}

const sent = (frames: Record<string, unknown>[]) =>
  frames.map(({ action, key, keyAction, text, target }) => ({
    action,
    key,
    keyAction,
    text,
    target,
  }));

test('types keys, shortcuts and text on the host of the activity’s Bluetooth device', async ({
  page,
}) => {
  const hub = await openMode(page, 'Keyboard');
  const keyboard = page.getByRole('group', { name: 'Keyboard' });

  await keyboard.getByRole('button', { name: 'Home', exact: true }).click();
  await keyboard.getByRole('button', { name: 'Ctrl' }).click();
  await keyboard.getByRole('button', { name: 'Ctrl+L' }).click();
  await page.getByRole('button', { name: 'Next track' }).click();
  await page.getByRole('textbox', { name: 'Text to type' }).fill('news');
  await page.getByRole('button', { name: 'Send' }).click();
  await page.getByRole('button', { name: 'Release all' }).click();

  await expect
    .poll(() => sent(hub.frames))
    .toEqual([
      { action: 'bt_key', key: 'keyboardhome', keyAction: 'tap', text: undefined, target: host },
      { action: 'bt_key', key: 'ctrl+l', keyAction: 'tap', text: undefined, target: host },
      { action: 'bt_key', key: 'next', keyAction: 'tap', text: undefined, target: host },
      { action: 'bt_text', key: undefined, keyAction: undefined, text: 'news', target: host },
      { action: 'bt_key', key: 'release_all', keyAction: 'tap', text: undefined, target: host },
    ]);
  await expect(page.getByRole('textbox', { name: 'Text to type' })).toHaveValue('');
});

test('a key the Hub cannot send over Bluetooth falls back to the device’s command', async ({
  page,
}) => {
  const hub = await openMode(page, 'Keyboard');
  hub.answerBt({ ok: false, code: 503, error: 'Bluetooth stack not running' });

  await page.getByRole('button', { name: 'Back', exact: true }).click();

  await expect
    .poll(() => hub.posts)
    .toEqual([{ path: 'ir-send', body: { deviceId: '2003', command: 'Back', live: true } }]);
  await expect(page.getByText('Back → Streaming Box · Back')).toBeVisible();
});

test('moves, taps and scrolls on the touchpad, and keeps its speed', async ({ page }) => {
  const hub = await openMode(page, 'Touchpad');
  await page.getByRole('combobox', { name: 'Pointer speed' }).selectOption('3');
  const box = (await page.getByRole('application', { name: 'Touchpad' }).boundingBox())!;

  await page.mouse.move(box.x + 100, box.y + 100);
  await page.mouse.down();
  await page.mouse.move(box.x + 120, box.y + 110);
  await page.mouse.up();
  await page.mouse.click(box.x + 60, box.y + 60);
  await page.getByRole('button', { name: 'Right click' }).click();

  await expect
    .poll(() =>
      hub.frames.map(({ dx, dy, mouseAction, button }) => ({ dx, dy, mouseAction, button })),
    )
    .toEqual([
      { dx: 60, dy: 30, mouseAction: undefined, button: undefined },
      { dx: undefined, dy: undefined, mouseAction: 'click', button: 'left' },
      { dx: undefined, dy: undefined, mouseAction: 'click', button: 'right' },
    ]);

  await page.reload();
  await page.getByRole('tab', { name: 'Touchpad' }).click();
  await expect(page.getByRole('combobox', { name: 'Pointer speed' })).toHaveValue('3');
});

test('the Bluetooth keyboard tool sends to the host picked and runs a macro there', async ({
  page,
}) => {
  const hub = await fakeHub(page, activityState('-1', 0), { bluetooth: true });
  const hosts = [
    { addr: 'AA:BB:CC:DD:EE:02', name: 'Laptop', connected: false, paired: true },
    { addr: host, name: 'Living room', connected: true, paired: true },
  ];
  await page.route('**/api/bt-status', (route) =>
    route.fulfill({
      json: { ok: true, running: true, connected: true, pairing: false, hosts },
    }),
  );
  await page.goto('/#/devices');
  await page.getByRole('link', { name: /Bluetooth keyboard/ }).click();

  await page.getByRole('combobox', { name: 'Send to' }).selectOption('Laptop');
  await page.getByRole('group', { name: 'Keyboard' }).getByRole('button', { name: 'Esc' }).click();
  await page.getByRole('textbox', { name: 'Script' }).fill('KEY home\nWAIT 10\nTEXT hi');
  await page.getByRole('button', { name: 'Run' }).click();
  await expect(page.getByText('Macro finished')).toBeVisible();

  expect(sent(hub.frames)).toEqual([
    { action: 'bt_key', key: 'escape', keyAction: 'tap', text: undefined, target: hosts[0].addr },
    { action: 'bt_key', key: 'home', keyAction: 'tap', text: undefined, target: hosts[0].addr },
    { action: 'bt_text', key: undefined, keyAction: undefined, text: 'hi', target: hosts[0].addr },
  ]);
});
