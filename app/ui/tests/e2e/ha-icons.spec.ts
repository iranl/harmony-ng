import { expect, test, type Page } from '@playwright/test';
import { inventoryFixture } from '../../src/test/fixtures/inventory.ts';
import { a11yHub } from './support/a11y-hub.ts';

/** The Home Assistant icons in a remote's settings (docs/API.md 12.6), in a real browser. */

const PNG = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==',
  'base64',
);

const headers = {
  'Access-Control-Allow-Origin': '*',
  'Access-Control-Allow-Headers': '*',
};

/** Serves the images and the icons chosen, and gives what the app saved, in order. */
async function iconsHub(page: Page): Promise<unknown[]> {
  const saves: unknown[] = [];
  let icons: Record<string, string> = { ha_light: 'custom_kodi.png' };
  await page.route('**/assets/icons/**', (route) =>
    route.fulfill({ body: PNG, contentType: 'image/png', headers }),
  );
  await page.route('**/api/ha-bridge/icons', (route) => {
    if (route.request().method() === 'POST') {
      const body = route.request().postDataJSON() as { icons: Record<string, string> };
      saves.push(body.icons);
      icons = Object.fromEntries(
        Object.entries({ ...icons, ...body.icons }).filter(([, file]) => file !== ''),
      );
    }
    return route.fulfill({ json: { ok: true, icons }, headers });
  });
  return saves;
}

test('the arrow keys look through the icons; only the button saves one', async ({ page }) => {
  await a11yHub(page);
  const saves = await iconsHub(page);
  await page.goto('/#/settings/remotes/1');
  const row = page.getByRole('button', { name: /^Lights/ });
  await row.focus();
  await page.keyboard.press('Enter');
  const sheet = page.getByRole('dialog', { name: 'Lights' });
  await sheet.getByRole('radio', { name: 'Kodi' }).focus();
  // Each press goes to another icon: the one picked keeps its place in the list.
  const seen = new Set<string>();
  for (let i = 0; i < 12; i += 1) {
    await page.keyboard.press('ArrowRight');
    seen.add(await page.evaluate(() => (document.activeElement as HTMLInputElement).value));
  }
  expect(seen.size).toBe(12);
  await expect(sheet).toBeVisible();
  expect(saves).toEqual([]);

  // The button stays in view, clear of the icon the keyboard is on.
  const use = sheet.getByRole('button', { name: 'Use this icon' });
  await expect(use).toBeInViewport({ ratio: 1 });
  const picked = await page.evaluate(() => {
    const radio = document.activeElement as HTMLInputElement;
    return { file: radio.value, bottom: radio.closest('label')!.getBoundingClientRect().bottom };
  });
  const button = (await use.boundingBox())!;
  expect(picked.bottom).toBeLessThanOrEqual(button.y);
  // No icon shows under it either, down to the end of the sheet.
  const { height } = (await sheet.boundingBox())!;
  const under = await page.evaluate(
    ([x, y, end]) => {
      const found: string[] = [];
      for (let at = y!; at < end!; at += 4)
        if (document.elementFromPoint(x!, at)?.closest('label')) found.push(`${at}`);
      return found;
    },
    [button.x + 20, button.y + button.height + 1, (await sheet.boundingBox())!.y + height],
  );
  expect(under).toEqual([]);
  // And nothing of the page lies over it, such as the Save bar.
  const over = await use.evaluate((element) => {
    const { left, top, width, height } = element.getBoundingClientRect();
    return [2, height / 2, height - 2].map((y) =>
      element.contains(document.elementFromPoint(left + width / 2, top + y)),
    );
  });
  expect(over).toEqual([true, true, true]);

  await use.focus();
  await page.keyboard.press('Enter');
  await expect(sheet).toBeHidden();
  await expect(row).toBeFocused();
  await expect.poll(() => saves).toEqual([{ ha_light: picked.file }]);
  await expect(row).toBeFocused();

  await page.getByRole('button', { name: 'Default Lights' }).focus();
  await page.keyboard.press('Enter');
  await expect(row).toContainText('Standard icon');
  await expect(row).toBeFocused();
  expect(saves).toHaveLength(2);
});

test('the rows show the icons of a Hub that does not serve the page', async ({ page }) => {
  const refused: string[] = [];
  page.on('console', (message) => {
    if (message.text().includes('Content Security Policy')) refused.push(message.text());
  });
  await page.addInitScript(() => {
    Object.assign(window, { __TAURI_INTERNALS__: {} });
    localStorage.setItem(
      'harmony-ng.hubs.saved',
      JSON.stringify([{ id: 'hub-den', name: 'Den', url: 'http://10.9.8.7:8089' }]),
    );
    localStorage.setItem('harmony-ng.hubs.active', 'hub-den');
  });
  await a11yHub(page);
  await page.route('http://10.9.8.7:8089/api/inventory', (route) =>
    route.fulfill({ json: inventoryFixture, headers }),
  );
  await iconsHub(page);
  await page.goto('/#/settings/remotes/1');
  const image = page.getByRole('button', { name: /^Lights/ }).locator('img');
  await image.scrollIntoViewIfNeeded();
  await expect(image).toHaveAttribute('src', /^data:image\/png/);
  expect(refused.filter((text) => text.includes('/assets/icons/'))).toEqual([]);
});
