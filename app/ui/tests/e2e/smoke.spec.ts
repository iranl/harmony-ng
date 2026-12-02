import { expect, test } from '@playwright/test';

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'expanded', width: 1024, height: 800 },
] as const;

for (const layout of layouts) {
  test.describe(`${layout.name} layout`, () => {
    test.use({ viewport: { width: layout.width, height: layout.height } });

    test('switches tabs, opens a deep route, reloads and goes back', async ({ page }) => {
      await page.goto('/');

      await expect(page).toHaveURL(/#\/remote$/);
      await expect(page.getByRole('heading', { name: 'Remote' })).toBeVisible();

      const navigation = page.getByRole('navigation', { name: 'Primary' });
      if (layout.name === 'compact') {
        await expect(page.locator('.bottom-bar')).toBeVisible();
        await expect(page.locator('.nav-rail')).toHaveCount(0);
      } else {
        await expect(page.locator('.nav-rail')).toBeVisible();
        await expect(page.locator('.bottom-bar')).toHaveCount(0);
      }

      for (const tab of ['Activities', 'Devices', 'Settings', 'Remote']) {
        await navigation.getByRole('link', { name: tab }).click();
        const heading = page.getByRole('heading', { name: tab });
        await expect(heading).toBeVisible();
        await expect(heading).toBeFocused();
        await expect(page).toHaveTitle(`${tab} \u2013 Harmony-NG`);
        await expect(navigation.getByRole('link', { name: tab })).toHaveAttribute(
          'aria-current',
          'page',
        );
      }

      await navigation.getByRole('link', { name: 'Devices' }).click();
      await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();

      await page.goto('/#/devices/tv-1');
      await expect(page.getByRole('heading', { name: 'Device' })).toBeVisible();
      await expect(page.getByRole('button', { name: 'Back' })).toBeVisible();
      if (layout.name === 'compact') {
        await expect(page.locator('.bottom-bar')).toHaveCount(0);
      }

      await page.reload();
      await expect(page.getByRole('heading', { name: 'Device' })).toBeVisible();

      await page.getByRole('button', { name: 'Back' }).click();
      await expect(page).toHaveURL(/#\/devices$/);
      await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
    });
  });
}
