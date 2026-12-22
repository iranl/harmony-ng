import { expect, test, type Page } from '@playwright/test';
import { a11yHub } from './support/a11y-hub.ts';

/** What a visit downloads (docs/UI_DESIGN.md section 16): the files asked for under assets/. */
function assetRequests(page: Page): string[] {
  const files: string[] = [];
  page.on('request', (request) => {
    const file = /\/assets\/(.+)$/.exec(new URL(request.url()).pathname)?.[1];
    if (file) files.push(file);
  });
  return files;
}

const languagesIn = (files: readonly string[]) =>
  files.flatMap((file) => /^(en|de|es|fr|it|nl|nb|nn)-[\w-]+\.js$/.exec(file)?.[1] ?? []);

for (const [locale, code] of [
  ['en-GB', 'en'],
  ['fr-FR', 'fr'],
  ['pt-PT', 'en'],
] as const) {
  test.describe(`a ${locale} browser`, () => {
    test.use({ locale });

    test(`loads ${code} and no other language, and no screen renderer`, async ({ page }) => {
      const files = assetRequests(page);
      await a11yHub(page);
      for (const tab of ['remote', 'activities', 'devices', 'settings']) {
        await page.goto(`/#/${tab}`);
        await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
      }
      await page.waitForLoadState('networkidle');

      expect(languagesIn(files)).toEqual([code]);
      expect(files.filter((file) => /^(remote_(preview|render)\.|themes\/)/.test(file))).toEqual(
        [],
      );
      await expect(page.locator('html')).toHaveAttribute('lang', code);
    });
  });
}

test.describe('a French browser', () => {
  test.use({ locale: 'fr-FR' });

  test('loads another language when it is picked, and only that one', async ({ page }) => {
    const files = assetRequests(page);
    await a11yHub(page);
    await page.goto('/#/settings/app');
    await page.getByRole('combobox', { name: 'Langue' }).selectOption('de');

    await expect(page.locator('html')).toHaveAttribute('lang', 'de');
    expect(languagesIn(files)).toEqual(['fr', 'de']);
  });

  test('starts in English when its language cannot be loaded', async ({ page }) => {
    await a11yHub(page);
    await page.route('**/assets/fr-*.js', (route) => route.abort());
    await page.goto('/#/settings');

    await expect(page.getByRole('heading', { level: 1, name: 'Settings' })).toBeVisible();
    await expect(page.locator('html')).toHaveAttribute('lang', 'en');
  });

  test('says to reload when English cannot be loaded either', async ({ page }) => {
    await a11yHub(page);
    await page.route(/\/assets\/(fr|en)-[\w-]+\.js$/, (route) => route.fulfill({ status: 404 }));
    await page.goto('/#/settings');

    await expect(page.getByRole('alert')).toHaveText(
      'The app could not be loaded. Reload the page.',
    );
  });
});

test('asks for its language again when the first request is lost', async ({ page }) => {
  await a11yHub(page);
  await page.route('**/assets/en-*.js', (route) => route.abort(), { times: 1 });
  await page.goto('/#/settings');

  await expect(page.getByRole('heading', { level: 1, name: 'Settings' })).toBeVisible();
});
