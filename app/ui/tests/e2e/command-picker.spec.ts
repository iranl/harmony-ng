import { expect, test, type Page } from '@playwright/test';
import { activityState, fakeHub } from './fake-hub.ts';

/** The command picker of the button editors, with devices of several hundred commands. */
const commands = Array.from({ length: 800 }, (_, index) => ({ name: `Code${index}` }));
const devices = [
  { id: '2001', name: 'Living Room TV', type: 'IR', commands },
  { id: '2002', name: 'Amplifier', type: 'IR', commands: [{ name: 'Mute' }, { name: 'Night' }] },
  ...Array.from({ length: 12 }, (_, index) => ({
    id: `30${index}`,
    name: `Bedroom device ${index}`,
    type: 'IR',
    commands: [...commands, { name: `Only${index}` }],
  })),
];

const field = (page: Page) => page.getByRole('button', { name: /^Command / });
const row = (page: Page, options: { name?: string; exact?: boolean; selected?: boolean } = {}) =>
  page.getByRole('listbox').getByRole('option', options);
const picker = (page: Page) => page.getByRole('dialog', { name: 'Choose a command' });

async function openForm(page: Page): Promise<void> {
  await fakeHub(page, activityState('1001', 2));
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.goto('/#/remote');
  await page.getByRole('button', { name: 'Edit on-screen buttons' }).click();
  await page.getByRole('button', { name: 'Add a button' }).click();
}

test.describe('on a phone, by touch', () => {
  test.use({ viewport: { width: 360, height: 780 }, hasTouch: true, isMobile: true });

  test('picks from another device, scrolls a long list and keeps the keyboard closed', async ({
    page,
  }) => {
    await openForm(page);
    await expect(field(page)).toHaveAccessibleName('Command Living Room TV › Code0');
    await field(page).tap();
    await expect(page.getByRole('combobox', { name: 'Search commands' })).not.toBeFocused();
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(360);
    for (const each of await row(page).all()) {
      expect((await each.boundingBox())!.height).toBeGreaterThanOrEqual(48);
    }

    // The rows come as the list scrolls.
    const list = page.getByRole('listbox');
    await expect(row(page)).toHaveCount(60);
    await list.evaluate((element) => element.scrollTo(0, element.scrollHeight));
    await expect(row(page)).toHaveCount(120);

    // The chips are one line that slides.
    const chip = picker(page).getByRole('button', { name: 'Bedroom device 11' });
    await expect(chip).not.toBeInViewport();
    await chip.tap();
    expect(await list.evaluate((element) => element.scrollTop)).toBe(0);
    await row(page, { name: 'Code3', exact: true }).tap();
    await expect(picker(page)).toHaveCount(0);
    await expect(field(page)).toHaveAccessibleName('Command Bedroom device 11 › Code3');
  });
});

test.describe('on a desktop', () => {
  test.use({ viewport: { width: 1440, height: 900 } });

  test('finds and picks a command by keyboard alone, without saving the form', async ({ page }) => {
    await openForm(page);
    await field(page).press('Enter');
    const search = page.getByRole('combobox', { name: 'Search commands' });
    await expect(search).toBeFocused();
    await page.keyboard.type('bedroom only7');
    await expect(row(page)).toHaveText([/Only7\s*Bedroom device 7/]);
    await page.keyboard.press('Enter');
    await expect(picker(page)).toHaveCount(0);
    await expect(page.getByRole('dialog', { name: 'New button' })).toBeVisible();
    await expect(field(page)).toBeFocused();
    await expect(field(page)).toHaveAccessibleName('Command Bedroom device 7 › Only7');

    // It opens on the current command, in view; Escape closes the picker only.
    await page.keyboard.press('Enter');
    await expect(search).toBeFocused();
    const current = row(page, { selected: true });
    await expect(current).toHaveText('Only7');
    await expect(current).toBeInViewport();
    await page.keyboard.press('PageUp');
    await expect(page.locator('.row.active')).toHaveText('Code792');
    await expect(page.locator('.row.active')).toBeInViewport();
    await page.keyboard.press('Escape');
    await expect(picker(page)).toHaveCount(0);
    await expect(field(page)).toBeFocused();
    await expect(field(page)).toHaveAccessibleName('Command Bedroom device 7 › Only7');
  });

  test('picks with two clicks, on the device it was on', async ({ page }) => {
    await openForm(page);
    await field(page).click();
    await row(page, { name: 'Code2', exact: true }).click();
    await expect(field(page)).toHaveAccessibleName('Command Living Room TV › Code2');
  });
});
