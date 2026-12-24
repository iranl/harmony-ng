import { expect, test, type Page } from '@playwright/test';
import { a11yHub } from './support/a11y-hub.ts';

/**
 * docs/UI_DESIGN.md 11: with the system's reduced motion on, nothing on screen moves. Every
 * animation the page runs (the CSS ones, and any through the Web Animations API, such as a Svelte
 * transition, which the reduced-motion rules of tokens.css do not reach) lasts a millisecond at
 * most, and no element keeps a longer transition or animation.
 */
async function motion(page: Page): Promise<string[]> {
  return page.evaluate(() => {
    const found: string[] = [];
    const name = (element: Element | null) =>
      element ? `${element.tagName.toLowerCase()}.${String(element.className).split(' ')[0]}` : '?';
    for (const animation of document.getAnimations()) {
      const timing = animation.effect?.getComputedTiming();
      const total = Number(timing?.endTime ?? 0);
      if (total > 1 || timing?.iterations === Infinity) {
        const target = (animation.effect as KeyframeEffect | null)?.target ?? null;
        found.push(`${name(target)} animates for ${total} ms`);
      }
    }
    const seconds = (value: string) =>
      Math.max(
        ...value
          .split(',')
          .map((part) => parseFloat(part) * (part.trim().endsWith('ms') ? 0.001 : 1)),
      );
    for (const element of document.querySelectorAll('*')) {
      const style = getComputedStyle(element);
      if (seconds(style.transitionDuration) > 0.001)
        found.push(`${name(element)} has a ${style.transitionDuration} transition`);
      if (style.animationName !== 'none' && seconds(style.animationDuration) > 0.001)
        found.push(`${name(element)} has a ${style.animationDuration} animation`);
    }
    return [...new Set(found)];
  });
}

test.use({ reducedMotion: 'reduce', viewport: { width: 360, height: 800 } });

test('tabs, a sheet, a dialog and a menu do not move with reduced motion', async ({ page }) => {
  await a11yHub(page);
  await page.goto('/#/activities');
  await page.waitForLoadState('networkidle');
  expect(await motion(page)).toEqual([]);

  await page.getByRole('link', { name: /^Watch TV/ }).click();
  await page.getByRole('button', { name: 'More for Watch TV' }).click();
  await expect(page.getByRole('menu')).toBeVisible();
  expect(await motion(page)).toEqual([]);
  await page.keyboard.press('Escape');
  await page.goBack();

  await page.getByRole('navigation').getByRole('link', { name: 'Remote' }).click();
  await page.getByRole('button', { name: 'More keys' }).click();
  await expect(page.getByRole('dialog', { name: 'More keys' })).toBeVisible();
  expect(await motion(page)).toEqual([]);
  await page.keyboard.press('Escape');

  await page.goto('/#/settings/remotes');
  await page.getByRole('button', { name: 'Unpair all' }).click();
  await expect(page.getByRole('alertdialog')).toBeVisible();
  expect(await motion(page)).toEqual([]);
});
