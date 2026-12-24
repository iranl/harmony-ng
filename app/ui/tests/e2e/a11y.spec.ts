import AxeBuilder from '@axe-core/playwright';
import { expect, test, type Page } from '@playwright/test';
import { activityStateIdleFixture } from '../../src/test/fixtures/activityState.ts';
import { inventoryFixture } from '../../src/test/fixtures/inventory.ts';
import { a11yHub } from './support/a11y-hub.ts';
import { overlays, screens } from './support/screens.ts';

/** WCAG 2.2 A and AA rules (docs/UI_DESIGN.md 3.1 and 12). */
const WCAG_TAGS = ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa', 'wcag22aa'];

/** Each critical or serious violation as `rule: element`, so a failure names what to fix. */
async function seriousViolations(page: Page): Promise<string[]> {
  const { violations } = await new AxeBuilder({ page }).withTags(WCAG_TAGS).analyze();
  return violations
    .filter(({ impact }) => impact === 'critical' || impact === 'serious')
    .flatMap(({ id, nodes }) => nodes.map(({ target }) => `${id}: ${target.join(' ')}`));
}

for (const theme of ['light', 'dark', 'signature', 'signature-glass'] as const) {
  for (const width of [360, 1440]) {
    test.describe(`${theme} theme at ${width} px`, () => {
      // Tall enough that no text scrolls under the top, save or bottom bar, where axe cannot
      // read its background; the reduced motion gives the settled screen, not a transition frame.
      const customTheme = theme === 'signature' || theme === 'signature-glass';
      if (customTheme) {
        test.beforeEach(async ({ page }) => {
          await page.addInitScript(
            (value) => localStorage.setItem('harmony-ng.theme', value),
            theme,
          );
        });
        test.afterEach(async ({ page }) => {
          await expect(page.locator('html')).toHaveAttribute('data-theme', theme);
        });
      }
      test.use({
        colorScheme: customTheme ? 'light' : theme,
        reducedMotion: 'reduce',
        viewport: { width, height: 4000 },
      });

      for (const [screen, text] of Object.entries(screens)) {
        test(`${screen} has no serious accessibility violation`, async ({ page }) => {
          await a11yHub(page);
          await page.goto(`/#${screen}`);
          await expect(page.getByText(text).first()).toBeVisible();
          // Every screen reads its data on arrival: the audit waits for the answers.
          await page.waitForLoadState('networkidle');
          expect(await seriousViolations(page)).toEqual([]);
        });
      }

      test('the Remote tab with nothing on has no serious accessibility violation', async ({
        page,
      }) => {
        await a11yHub(page, activityStateIdleFixture);
        await page.goto('/#/remote');
        await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);
      });

      for (const { screen, button, name, role } of overlays) {
        test(`${screen} with ${name} open has no serious accessibility violation`, async ({
          page,
        }) => {
          await a11yHub(page);
          await page.goto(`/#${screen}`);
          await page.getByRole('button', { name: button, exact: true }).click();
          await expect(page.getByRole(role ?? 'dialog')).toHaveAccessibleName(name);
          await page.waitForLoadState('networkidle');
          expect(await seriousViolations(page)).toEqual([]);
        });
      }

      test('the command picker, listing and searching, has no serious violation', async ({
        page,
      }) => {
        await a11yHub(page);
        await page.goto('/#/remote/edit/1001');
        await page.getByRole('button', { name: /^HDMI 1,/ }).click();
        const list = page.getByRole('listbox');
        await expect(list.getByRole('option', { selected: true })).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);
        await page.getByRole('combobox', { name: 'Search commands' }).fill('toggle');
        await expect(list.getByRole('option', { name: /PowerToggle/ }).first()).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);
      });

      test('the transition preview with its result has no serious accessibility violation', async ({
        page,
      }) => {
        await a11yHub(page);
        await page.goto('/#/activities');
        await page.getByText('Transition preview').click();
        await page.getByRole('button', { name: 'Simulate' }).click();
        await expect(page.getByText('The remote and the app switch to Watch TV')).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);
      });

      test('the rules of a step, unfolded, have no serious accessibility violation', async ({
        page,
      }) => {
        await a11yHub(page);
        const devices = inventoryFixture.devices.map((device) => ({
          ...device,
          stateSource: 'probe',
        }));
        await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
        await page.goto('/#/activities/1001/edit');
        await page.getByRole('button', { name: 'Steps', exact: true }).click();
        await page.getByText('When it is done, and if it fails').first().click();
        await page
          .getByRole('combobox', { name: 'The step is done' })
          .first()
          .selectOption('verified');
        await expect(page.getByRole('combobox', { name: 'Its state shows' })).toHaveValue('on');
        await page.getByRole('combobox', { name: 'If it fails' }).first().selectOption('abort');
        await expect(page.getByText(/^The steps left are not sent/)).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);
      });

      test('the dry run and Hub out of reach banners have no serious violation', async ({
        page,
      }) => {
        await a11yHub(page);
        await page.route('**/api/settings', (route) =>
          route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: true } }),
        );
        await page.goto('/#/settings');
        await expect(page.getByText(/^Dry run on/)).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);

        await page.unrouteAll();
        await page.route(/\/(health|api\/.*)$/, (route) => route.abort('connectionrefused'));
        await page.routeWebSocket('**/ws', (ws) => ws.close());
        await page.reload();
        await expect(page.getByText('Connecting to the Hub…')).toBeVisible();
        expect(await seriousViolations(page)).toEqual([]);
      });

      // The translucent rows only appear on the compact Classic home screen.
      if (theme === 'signature-glass' && width === 360) {
        for (const screen of ['/activities', '/devices']) {
          test(`Classic ${screen} has no serious accessibility violation`, async ({ page }) => {
            await page.addInitScript(() =>
              localStorage.setItem('harmony-ng.home-layout', 'classic'),
            );
            await a11yHub(page);
            await page.goto(`/#${screen}`);
            await expect(page.getByText(screens[screen]).first()).toBeVisible();
            await expect(page.getByRole('link', { name: 'Devices', exact: true })).toBeVisible();
            expect(await seriousViolations(page)).toEqual([]);
          });
        }
      }
    });
  }
}
