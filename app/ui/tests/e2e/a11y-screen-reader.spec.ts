import { expect, test, type Page } from '@playwright/test';
import { activityState, completed, fakeHub, step } from './fake-hub.ts';
import { a11yHub } from './support/a11y-hub.ts';

/**
 * What a screen reader is told (docs/UI_DESIGN.md 12) and the axe-core audit cannot judge: names
 * that tell buttons apart, the changes announced, and the focus when a screen replaces another.
 */
const said = (page: Page, text: string) =>
  expect(page.locator('main > [aria-live="polite"]').filter({ hasText: text })).toHaveCount(1);

for (const width of [360, 1280]) {
  test.describe(`at ${width} px`, () => {
    test.use({ viewport: { width, height: 800 } });

    test('an activity that starts, runs and stops is announced, and the focus is kept', async ({
      page,
    }) => {
      const hub = await fakeHub(page);
      await page.goto('/#/remote');
      const tile = page
        .getByRole('list', { name: 'Activities' })
        .getByRole('button', { name: /Watch TV/ });
      await tile.focus();
      await page.keyboard.press('Enter');
      await expect(page.getByRole('heading', { name: 'Starting Watch TV…' })).toBeFocused();
      await said(page, 'Starting Watch TV…');

      hub.send(activityState('-1', 1), step('1001', 1, 1, 'Living Room TV PowerOn'));
      hub.send(activityState('1001', 2), completed('1001'));
      await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeFocused();
      await said(page, 'Watch TV · Running');

      await page.getByRole('group', { name: 'Keypad' }).getByRole('button', { name: 'OK' }).focus();
      hub.send(activityState('-1', 0), completed('-1'));
      await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeFocused();
      await said(page, 'Everything’s off');
    });
  });
}

test('an activity started from its row leaves the focus on the page', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities');
  await page.getByRole('button', { name: 'Start Watch TV' }).focus();
  await page.keyboard.press('Enter');
  hub.send(activityState('1001', 2), completed('1001'));
  await expect(page.getByRole('button', { name: 'Turn off Watch TV' })).toBeVisible();
  await expect(page.getByRole('heading', { name: 'Activities', exact: true })).toBeFocused();
  await said(page, 'Watch TV · Running');
});

test('each step of a wizard gives the focus to its question', async ({ page }) => {
  await a11yHub(page);
  await page.goto('/#/activities/1001/edit');
  await page.getByRole('button', { name: 'Next: Devices and roles' }).click();
  await expect(page.getByRole('heading', { name: 'Which devices does it use?' })).toBeFocused();

  await page.goto('/#/devices/new');
  await page.getByRole('button', { name: /^Infrared/ }).click();
  await expect(page.getByRole('heading', { level: 2 }).first()).toBeFocused();
});

test('the live region of a Save bar takes no room while it is empty', async ({ page }) => {
  await page.setViewportSize({ width: 360, height: 800 });
  await a11yHub(page);
  await page.goto('/#/settings/network');
  // Three buttons fill the row on a phone: a region left in it would add a line above them.
  const bar = page.locator('.save-bar').first();
  await expect(bar.locator('.actions')).toBeVisible();
  const above = await bar.evaluate((element) => {
    const style = getComputedStyle(element);
    const start = parseFloat(style.borderTopWidth) + parseFloat(style.paddingTop);
    const actions = element.querySelector('.actions')!.getBoundingClientRect();
    return actions.top - element.getBoundingClientRect().top - start;
  });
  expect(above).toBeCloseTo(0, 0);
});

/** Screens where a label comes back on several rows, cards or forms. */
const repeated: Record<string, string> = {
  '/devices/2001/settings': 'More: Warm-up time (ms)',
  '/settings/network': 'Forget OldNet',
  '/settings/plugins': 'Uninstall Demo Wake',
  '/settings/system': 'Turn off Bluetooth',
  '/settings/users': 'Change Identity provider',
};

for (const [screen, name] of Object.entries(repeated)) {
  test(`no two buttons of ${screen} have the same name`, async ({ page }) => {
    await a11yHub(page);
    await page.goto(`/#${screen}`);
    await expect(page.getByRole('button', { name, exact: true })).toBeVisible();
    await page.waitForLoadState('networkidle');
    const names = [...(await page.locator('main').ariaSnapshot()).matchAll(/button "([^"]+)"/g)]
      .map(([, found]) => found)
      // The eye of each password field, read right after its field.
      .filter((found) => found !== 'Show password');
    expect(names.filter((found, index) => names.indexOf(found) !== index)).toEqual([]);
  });
}
