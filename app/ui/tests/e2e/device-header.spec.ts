import { expect, test, type Page } from '@playwright/test';
import type { Device } from '../../src/lib/services/types';
import { deviceStateOnFixture } from '../../src/test/fixtures/deviceState.ts';
import { activityState, fakeHub } from './fake-hub.ts';

/** The device page's header (docs/UI_DESIGN.md 7.5) on each window class. */
const commands = (count: number) => [
  'VolumeUp',
  'VolumeDown',
  ...Array.from({ length: count - 2 }, (_, index) => `Command${index}`),
];
const receiver: Device = {
  id: '2001',
  name: 'The living room receiver with a name far too long for any field of this page',
  type: 'IR',
  manufacturer: 'Example',
  model: 'Amplifier-1',
  commands: commands(255),
};
const player: Device = { id: '2002', name: 'Player', type: 'BT', commands: commands(12) };
const others = Array.from({ length: 60 }, (_, index): Device => ({
  id: `${3000 + index}`,
  name: `Device ${index}`,
  type: 'IR',
  commands: commands(3),
}));

/** Sets the app's font: the one a system falls back on may be wider, or have fewer weights. */
async function useFont(page: Page, family: string): Promise<void> {
  await page.addStyleTag({
    content: `:root { --font-sans: ${family}, sans-serif !important; }`,
  });
}

async function open(page: Page, path: string): Promise<void> {
  const hub = await fakeHub(page, activityState('-1', 0));
  await page.route('**/api/inventory', (route) =>
    route.fulfill({ json: { devices: [receiver, player, ...others] } }),
  );
  await page.goto(`/#${path}`);
  hub.send({ type: 'device_state', devices: [deviceStateOnFixture] });
  await expect(page.getByText('HDMI 1', { exact: true })).toBeVisible();
}

const picker = (page: Page) => page.locator('main select').first();
const tabs = (page: Page) => page.getByRole('tablist');
const settingsLink = (page: Page) => page.locator('main a[href$="/settings"]');
const panel = (page: Page) => page.getByRole('tabpanel');

async function box(page: Page, of: (page: Page) => ReturnType<Page['locator']>) {
  const found = (await of(page).boundingBox())!;
  return { ...found, right: found.x + found.width, middle: found.y + found.height / 2 };
}

/** How far apart the middles of the picker and of the tabs are. */
async function offset(page: Page): Promise<number> {
  return Math.abs((await box(page, picker)).middle - (await box(page, tabs)).middle);
}

for (const width of [840, 1440]) {
  test.describe(`at ${width} px`, () => {
    test.use({ viewport: { width, height: 900 } });

    test('the picker and the tabs share one row, in one place on the three tabs', async ({
      page,
    }) => {
      await open(page, '/devices/2001');
      // A font whose 500 and 600 weights differ, as on Linux.
      await useFont(page, 'Arial');
      const places = [];
      for (const name of [/^Remote$/, /^Controls$/, /^Commands/]) {
        await page.getByRole('tab', { name }).click();
        await expect(page.getByRole('tab', { name })).toHaveAttribute('aria-selected', 'true');
        // From the start of the page, whose width is the route's.
        const start = (await box(page, picker)).x;
        const { x, y, right } = await box(page, tabs);
        places.push({ y, x: x - start, right: right - start });
        expect(await offset(page)).toBeLessThanOrEqual(1);
        expect((await box(page, picker)).right).toBeLessThan(x);
        // Both rows end where the page does.
        const end = (await box(page, panel)).right;
        expect(right).toBeCloseTo(end, 0);
        expect((await box(page, settingsLink)).right).toBeCloseTo(end, 0);
      }
      for (const place of places) {
        expect(place.y).toBe(places[0].y);
        // The bold label of the selected tab moves nothing.
        expect(Math.abs(place.x - places[0].x)).toBeLessThan(0.5);
        expect(Math.abs(place.right - places[0].right)).toBeLessThan(0.5);
      }
    });

    test('a device with two tabs keeps the tab, the row and the focus', async ({ page }) => {
      await open(page, '/devices/2001/commands');
      const before = await box(page, tabs);
      await picker(page).focus();
      await picker(page).selectOption('2002');
      await expect(page).toHaveURL(/#\/devices\/2002\/commands$/);
      await expect(page.getByRole('tab')).toHaveText(['Remote', 'Commands (12)']);
      await expect(picker(page)).toBeFocused();
      expect(await offset(page)).toBeLessThanOrEqual(1);
      expect((await box(page, tabs)).right).toBeCloseTo(before.right, 0);
    });

    test('Tab goes from the picker to the tabs, then to the settings', async ({ page }) => {
      await open(page, '/devices/2001');
      const field = page.getByRole('combobox', { name: 'Device', exact: true });
      await field.focus();
      await page.keyboard.press('Tab');
      await expect(page.getByRole('tab', { name: 'Remote' })).toBeFocused();
      await expect(page.getByRole('tablist', { name: 'Device views' })).toBeVisible();
      await page.keyboard.press('Tab');
      const settings = page.getByRole('link', { name: 'Device settings' });
      await expect(settings).toBeFocused();
      await expect(page.getByRole('button', { name: 'Device settings' })).toHaveCount(0);
      await page.keyboard.press('Enter');
      await expect(page).toHaveURL(/#\/devices\/2001\/settings$/);
      await page.getByRole('button', { name: 'Back' }).click();
      await expect(page).toHaveURL(/#\/devices\/2001$/);
    });
  });
}

for (const locale of ['de', 'en', 'es', 'fr', 'it', 'nb', 'nl', 'nn']) {
  test.describe(`in ${locale}`, () => {
    test.use({ locale, viewport: { width: 840, height: 900 } });

    test('the header keeps one row at 840 px, and wraps with large text', async ({ page }) => {
      await open(page, '/devices/2001');
      await expect(page.locator('html')).toHaveAttribute('lang', new RegExp(`^${locale}`));
      await useFont(page, 'Verdana, "DejaVu Sans"');
      expect(await offset(page)).toBeLessThanOrEqual(1);
      // One line of text per tab.
      expect((await box(page, tabs)).height).toBeLessThanOrEqual(56);
      // Its states wrap beside the settings, which stay at the end of the second row.
      expect((await box(page, settingsLink)).right).toBeCloseTo((await box(page, tabs)).right, 0);
      expect((await box(page, settingsLink)).y).toBeLessThan(
        (await box(page, (page) => page.getByText('Example App'))).y + 32,
      );
      for (const size of ['100%', '200%']) {
        await page.addStyleTag({ content: `html { font-size: ${size}; }` });
        for (const part of [picker, tabs, settingsLink])
          expect((await box(page, part)).right).toBeLessThanOrEqual(840);
        expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(840);
      }
      // At 200%, the tabs are under the picker.
      const field = await box(page, picker);
      expect((await box(page, tabs)).y).toBeGreaterThan(field.y + field.height);
    });
  });
}

for (const viewport of [
  { width: 390, height: 844 },
  { width: 839, height: 900 },
  // A phone on its side is wide enough, and keeps the compact page.
  { width: 844, height: 390 },
]) {
  test.describe(`at ${viewport.width} x ${viewport.height}`, () => {
    test.use({ viewport });

    test('the tabs stay under the picker, and the settings in the top bar', async ({ page }) => {
      await open(page, '/devices/2001');
      const [field, track] = [await box(page, picker), await box(page, tabs)];
      expect(track.y).toBeGreaterThan(field.y + field.height);
      await expect(settingsLink(page)).toHaveCount(0);
      await page.getByRole('banner').getByRole('button', { name: 'Device settings' }).click();
      await expect(page).toHaveURL(/#\/devices\/2001\/settings$/);
    });
  });
}
