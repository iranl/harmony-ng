import { test, expect, type Page } from '@playwright/test';
import { fakeHub, activityState } from './fake-hub.ts';
import type { Device } from '../../src/lib/services/types';

const receiver: Device = {
  id: '2001',
  name: 'Cinema',
  type: 'IR',
  model: 'STR-AN1000',
  manufacturer: 'Sony',
  commands: [
    'PowerToggle',
    'VolumeUp',
    'Mute',
    'VolumeDown',
    'DirectionUp',
    'DirectionDown',
    'DirectionLeft',
    'DirectionRight',
    'OK',
    'InputTv',
    'InputMediaBox',
    'InputBd/Dvd',
    'InputSa-Cd/Cd',
    'InputBluetooth',
    'PureDirect',
    'Movie',
    'Music',
    '2Ch/Multi',
    'Subwoofer +',
    'Subwoofer -',
    'Zone2VolumeUp',
    'Zone2VolumeDown',
    'Zone2Mute',
    'PresetNext',
    'PresetPrev',
    'BassUp',
    'BassDown',
  ],
};
async function start(page: Page, device = receiver) {
  const hub = await fakeHub(page, activityState('-1', 0));
  await page.route('**/api/inventory', (r) => r.fulfill({ json: { devices: [device] } }));
  await page.goto('/#/devices/2001/controls');
  await expect(page.getByRole('tab', { name: 'Controls' })).toHaveAttribute(
    'aria-selected',
    'true',
  );
  return () => hub.posts.filter((p) => p.path === 'ir-send').map((p) => p.body);
}
for (const width of [320, 390, 768, 820, 1024, 1440]) {
  test('device controls adapt at ' + width + 'px with large text', async ({ page }) => {
    await page.setViewportSize({ width, height: 850 });
    const sends = await start(page);
    for (const scale of [100, 200]) {
      await page.addStyleTag({ content: 'html{font-size:' + scale + '%}' });
      const keys = page.locator('.panel-layout button:visible');
      expect(await keys.count()).toBeGreaterThan(12);
      expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
        width,
      );
      expect(
        await keys.evaluateAll((elements) =>
          elements
            .filter(
              (e) =>
                e.scrollWidth > e.clientWidth + 1 ||
                e.getBoundingClientRect().width < 44 ||
                e.getBoundingClientRect().height < 44,
            )
            .map((e) => e.getAttribute('aria-label')),
        ),
      ).toEqual([]);
    }
    expect(sends()).toEqual([]);
  });
}
test('inputs, paired adjustments and separate zone volume use the exact IR codes', async ({
  page,
}) => {
  const sends = await start(page);
  const button = (name: string) => page.getByRole('button', { name, exact: true });
  await button('BD / DVD').click();
  await button('Subwoofer +').click();
  await button('Zone 2 Mute').press('Enter');
  await expect.poll(sends).toEqual(
    ['InputBd/Dvd', 'Subwoofer +', 'Zone2Mute'].map((command) => ({
      deviceId: '2001',
      command,
      live: true,
    })),
  );
  await button('Volume up').hover();
  await page.mouse.down();
  await expect
    .poll(sends)
    .toContainEqual({ deviceId: '2001', command: 'VolumeUp', live: true, action: 'hold' });
  await page.mouse.up();
  await expect
    .poll(() => sends().at(-1))
    .toEqual({ deviceId: '2001', command: 'VolumeUp', live: true, action: 'release' });
  await page.getByRole('tab', { name: 'Remote', exact: true }).click();
  await expect(page.getByRole('group', { name: 'Keypad' })).toBeVisible();
  await page.getByRole('tab', { name: /Commands/ }).click();
  await expect(page.getByRole('searchbox', { name: 'Search commands' })).toBeVisible();
});
test('a combined device preserves a duplicate name on its IR transport', async ({ page }) => {
  const sends = await start(page, {
    ...receiver,
    type: 'Combined',
    transports: ['http', 'ir'],
    commands: [
      { id: 3, transport: 'http', name: 'InputHDMI1' },
      { id: 4, transport: 'ir', name: 'InputHDMI1' },
    ],
  });
  await page.locator('.panel-layout button').click();
  await expect
    .poll(sends)
    .toEqual([
      { deviceId: '2001', command: 'InputHDMI1', live: true, commandId: '4', transport: 'ir' },
    ]);
});
test('an unknown device gets a compact default with paged keys and no made-up buttons', async ({
  page,
}) => {
  const sends = await start(page, {
    id: '2001',
    name: 'Unlisted',
    type: 'IR',
    commands: Array.from({ length: 150 }, (_, i) => 'Custom setting ' + i),
  });
  await expect(page.getByRole('button', { name: 'Volume up' })).toHaveCount(0);
  await expect(page.locator('.panel-layout .remote-key')).toHaveCount(24);
  await page.getByRole('button', { name: /More keys/ }).click();
  await page.getByRole('button', { name: 'Custom setting 47' }).click();
  await expect
    .poll(sends)
    .toEqual([{ deviceId: '2001', command: 'Custom setting 47', live: true }]);
});

test('hovering a compact panel key keeps the target still, even with a long preview', async ({
  page,
}) => {
  await page.setViewportSize({ width: 390, height: 844 });
  const sends = await start(page, {
    id: '2001',
    name: 'Disc player in the home theatre',
    type: 'IR',
    commands: ['ChapterNext', 'ChapterPrev', 'PopupMenu'],
  });
  const key = page.getByRole('button', { name: 'Chapter Next', exact: true });
  await expect(key).toBeVisible();
  const before = (await key.boundingBox())!;
  await page.mouse.move(before.x + before.width / 2, before.y + 2);
  const positions = await key.evaluate(async (button) => {
    const tops: number[] = [];
    for (let i = 0; i < 6; i++) {
      await new Promise(requestAnimationFrame);
      tops.push(button.getBoundingClientRect().top);
    }
    return tops;
  });
  expect(positions).toEqual(Array(6).fill(before.y));
  await expect(page.locator('.console .preview')).toContainText('ChapterNext');
  await page.mouse.click(before.x + before.width / 2, before.y + 2);
  await expect.poll(sends).toEqual([{ deviceId: '2001', command: 'ChapterNext', live: true }]);
});
