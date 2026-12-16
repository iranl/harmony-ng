import AxeBuilder from '@axe-core/playwright';
import { expect, test, type Page } from '@playwright/test';
import { activityStateIdleFixture } from '../../src/test/fixtures/activityState.ts';
import { a11yHub } from './support/a11y-hub.ts';

/** The four tabs and their main sub-pages, against a Hub that answers with the test fixtures. */
const screens = [
  '/remote',
  '/activities',
  '/activities/1001/edit',
  '/activities/new',
  '/devices',
  '/devices/2001',
  '/devices/2001/commands',
  '/devices/2001/settings',
  '/devices/new',
  '/devices/tools/ir-lab',
  '/settings',
  '/settings/app',
  '/settings/hub',
  '/settings/hubs',
  '/settings/network',
  '/settings/bluetooth',
  '/settings/remotes',
  '/settings/integrations',
  '/settings/plugins',
  '/settings/backup',
  '/settings/users',
  '/settings/system',
];

/** WCAG 2.2 A and AA rules (docs/UI_DESIGN.md 3.1 and 12). */
const WCAG_TAGS = ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa', 'wcag22aa'];

/** Each critical or serious violation as `rule: element`, so a failure names what to fix. */
async function seriousViolations(page: Page): Promise<string[]> {
  const { violations } = await new AxeBuilder({ page }).withTags(WCAG_TAGS).analyze();
  return violations
    .filter(({ impact }) => impact === 'critical' || impact === 'serious')
    .flatMap(({ id, nodes }) => nodes.map(({ target }) => `${id}: ${target.join(' ')}`));
}

for (const colorScheme of ['light', 'dark'] as const) {
  for (const width of [360, 1440]) {
    test.describe(`${colorScheme} theme at ${width} px`, () => {
      // Tall enough that no text scrolls under the top, save or bottom bar, where axe cannot
      // read its background; the reduced motion gives the settled screen, not a transition frame.
      test.use({ colorScheme, reducedMotion: 'reduce', viewport: { width, height: 4000 } });

      for (const screen of screens) {
        test(`${screen} has no serious accessibility violation`, async ({ page }) => {
          await a11yHub(page);
          await page.goto(`/#${screen}`);
          await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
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
    });
  }
}
