import { expect, test } from '@playwright/test';
import { pseudoCatalog } from '../../src/lib/i18n/pseudo.ts';
import { a11yHub } from './support/a11y-hub.ts';

/**
 * docs/UI_DESIGN.md 4 and 13: at 360 and 600 px, with the long pseudo-locale (30 % longer, short
 * labels up to three times) and the browser text at 100 and 200 %, no screen scrolls sideways, cuts
 * a text or puts one past the screen's edge.
 */
/** The running remote in its split layout, the preference the app keeps for it. */
const splitRemote = '/remote, split layout';

const screens = [
  '/remote',
  splitRemote,
  '/activities',
  '/activities/1001/edit',
  '/activities/new',
  '/devices',
  '/devices/hidden',
  '/devices/2001/commands',
  '/devices/2001/settings',
  '/devices/new',
  '/devices/new/type/commands/2006',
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

/**
 * The texts that do not fit: each element with text of its own that is cut (hidden overflow or an
 * ellipsis) or reaches past the screen's right edge outside a row that scrolls sideways. A
 * visually hidden text (1 px) is left out.
 */
function textsThatDoNotFit(): string[] {
  const found: string[] = [];
  if (document.scrollingElement!.scrollWidth > innerWidth + 1)
    found.push('the page scrolls sideways');
  for (const element of document.querySelectorAll<HTMLElement>('body *')) {
    const box = element.getBoundingClientRect();
    if (box.width <= 1 || box.height <= 1 || element.closest('svg, select, pre, textarea'))
      continue;
    const ownText = [...element.childNodes].some(
      (node) => node.nodeType === Node.TEXT_NODE && node.textContent!.trim() !== '',
    );
    if (!ownText) continue;
    const style = getComputedStyle(element);
    const name = `"${element.textContent!.trim().slice(0, 40)}"`;
    const cuts =
      /hidden|clip/.test(style.overflowX + style.overflowY) || style.textOverflow === 'ellipsis';
    if (
      cuts &&
      (element.scrollWidth > element.clientWidth + 1 ||
        element.scrollHeight > element.clientHeight + 2)
    )
      found.push(`${name} is cut`);
    let scroller = element.parentElement;
    while (scroller && !/auto|scroll/.test(getComputedStyle(scroller).overflowX))
      scroller = scroller.parentElement;
    if (!scroller && box.right > innerWidth + 1) found.push(`${name} runs past the edge`);
  }
  return found;
}

test.use({ locale: 'de-DE' });

// A phone, then the narrowest window with the rail, which leaves the page 464 px.
for (const [width, textSize] of [
  [360, '100%'],
  [360, '200%'],
  [600, '100%'],
  [600, '200%'],
] as const) {
  for (const screen of screens) {
    test(`${screen} fits ${width} px with long texts at ${textSize}`, async ({ page }) => {
      await page.setViewportSize({ width, height: 800 });
      // The German catalogue is replaced by the pseudo-locale, which the app does not ship.
      await page.route('**/assets/de-*.js', (route) =>
        route.fulfill({
          contentType: 'text/javascript',
          body: `export default ${JSON.stringify(pseudoCatalog)};`,
        }),
      );
      if (screen === splitRemote)
        await page.addInitScript(() => localStorage.setItem('harmony-ng.remote-layout', 'split'));
      await a11yHub(page);
      await page.goto(`/#${screen === splitRemote ? '/remote' : screen}`);
      await page.waitForLoadState('networkidle');
      // The padding of the pseudo-locale: its catalogue is the one on screen.
      await expect(page.locator('main')).toContainText('·]');
      await page.addStyleTag({ content: `html { font-size: ${textSize}; }` });
      expect(await page.evaluate(textsThatDoNotFit)).toEqual([]);
    });
  }
}

test.describe('at 768 px', () => {
  test.use({ viewport: { width: 768, height: 800 } });

  test("the wizard's step bars stay level when one name takes more lines", async ({ page }) => {
    await a11yHub(page);
    await page.goto('/#/activities/new');
    const wizard = page
      .getByRole('navigation')
      .filter({ has: page.locator('[aria-current="step"]') });
    const steps = wizard.getByRole('button');
    await steps
      .first()
      .locator('span')
      .evaluate((name) => {
        name.textContent = 'A step name long enough to take three lines';
      });
    const bottoms = await steps.evaluateAll((buttons) =>
      buttons.map((button) => Math.round(button.getBoundingClientRect().bottom)),
    );
    expect(bottoms.length).toBeGreaterThan(1);
    expect(new Set(bottoms).size).toBe(1);
  });
});
