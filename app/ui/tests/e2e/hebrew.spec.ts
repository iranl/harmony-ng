import { expect, test } from '@playwright/test';
import { activityState, fakeHub } from './fake-hub';

for (const width of [320, 390, 1280]) {
  test(`Hebrew layout, language persistence and technical controls at ${width}px`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height: 900 });
    const errors: string[] = [];
    page.on('pageerror', (error) => errors.push(error.message));
    await fakeHub(page, activityState('1001', 2));
    await page.addInitScript(() => {
      if (!localStorage.getItem('harmony-ng.locale'))
        localStorage.setItem('harmony-ng.locale', 'he');
    });
    for (const route of ['/remote', '/activities', '/devices', '/settings', '/settings/app']) {
      await page.goto(`/#${route}`);
      await expect(page.locator('html')).toHaveAttribute('lang', 'he');
      await expect(page.locator('html')).toHaveAttribute('dir', 'rtl');
      await expect(page.locator('main')).toBeVisible();
      await expect
        .poll(() => page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1))
        .toBe(true);
      if (route === '/remote') {
        const keypad = page.locator('.keypad');
        await expect(keypad).toBeVisible();
        await expect(keypad).toHaveAttribute('dir', 'ltr');
      }
    }
    await page.reload();
    await expect(page.locator('html')).toHaveAttribute('dir', 'rtl');
    const language = page.getByRole('combobox').first();
    await language.selectOption('en');
    await expect(page.locator('html')).toHaveAttribute('dir', 'ltr');
    await expect
      .poll(() => page.evaluate(() => localStorage.getItem('harmony-ng.locale')))
      .toBe('en');
    await page.reload();
    await expect(page.locator('html')).toHaveAttribute('dir', 'ltr');
    await language.selectOption('he');
    await expect(page.locator('html')).toHaveAttribute('dir', 'rtl');
    expect(errors).toEqual([]);
  });
}
