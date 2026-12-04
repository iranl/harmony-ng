import { expect, test } from '@playwright/test';

test('shows the application name', async ({ page }) => {
  await page.goto('/');

  await expect(page.getByRole('heading', { name: 'Harmony-NG' })).toBeVisible();
});
