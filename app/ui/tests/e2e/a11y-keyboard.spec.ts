import { expect, test, type Locator, type Page } from '@playwright/test';
import { a11yHub } from './support/a11y-hub.ts';

/** docs/UI_DESIGN.md 8 and 12, by keyboard alone, against a Hub that answers with the fixtures. */

const OVERLAYS = '[role="dialog"], [role="alertdialog"], [role="menu"]';

async function open(page: Page, screen: string, textSize = '100%'): Promise<void> {
  await a11yHub(page);
  await page.goto(`/#${screen}`);
  await page.addStyleTag({ content: `html { font-size: ${textSize} }` });
  await page.waitForLoadState('networkidle');
}

/**
 * The focused element: whether it shows its focus (its outline and shadow, or those of its three
 * nearest ancestors where a ring sits on a wrapper, change once it is blurred), whether it is in
 * view, and whether something else covers its centre or a sticky bar the edges of its ring. Null once the focus left the
 * page, or came back to a stop already seen by the walk named `walk`: some browsers wrap the focus
 * around the page instead of handing it to their own controls.
 */
function focusState(walk: string): {
  name: string;
  ringShown: boolean;
  inView: boolean;
  covered: boolean;
} | null {
  const element = document.activeElement;
  if (!(element instanceof HTMLElement) || element === document.body) return null;
  if (element.dataset.walk === walk) return null;
  element.dataset.walk = walk;
  const ring = () => {
    const styles: string[] = [];
    for (let node: Element | null = element, depth = 0; node && depth < 4; depth += 1) {
      const style = getComputedStyle(node);
      // The transparent outline of :focus-visible is for forced colours: it shows nothing here.
      const hidden = style.outlineStyle === 'none' || style.outlineColor === 'rgba(0, 0, 0, 0)';
      const outline = hidden ? 'none' : style.outline;
      styles.push(`${outline} ${style.boxShadow}`);
      node = node.parentElement;
    }
    return styles.join(' | ');
  };
  const focused = ring();
  element.blur();
  const blurred = ring();
  element.focus();
  const box = element.getBoundingClientRect();
  const inView = box.bottom > 0 && box.top < innerHeight && box.right > 0 && box.left < innerWidth;
  const x = Math.min(Math.max(box.left + box.width / 2, 0), innerWidth - 1);
  // Under a sticky or fixed bar the element is not part of, at height y.
  const underBar = (y: number) => {
    let node = document.elementFromPoint(x, Math.min(Math.max(y, 0), innerHeight - 1));
    for (; node; node = node.parentElement) {
      if (node.contains(element)) return false;
      if (/sticky|fixed/.test(getComputedStyle(node).position)) return true;
    }
    return false;
  };
  const top = document.elementFromPoint(
    x,
    Math.min(Math.max(box.top + box.height / 2, 0), innerHeight - 1),
  );
  const name = element.getAttribute('aria-label') ?? element.textContent ?? element.tagName;
  return {
    name: name.replace(/\s+/g, ' ').trim().slice(0, 40),
    ringShown: focused !== blurred,
    inView,
    covered:
      (top !== null && !element.contains(top) && !top.contains(element)) ||
      // The ring reaches 4 px past the control (--focus-ring): its top and bottom edges show too.
      underBar(box.top - 3) ||
      underBar(box.bottom + 3),
  };
}

/**
 * Presses `key` until the focus leaves the page or comes round again, checking at each stop that the control shows its
 * focus and is in view, clear of the sticky bars. Returns the names of the stops.
 */
async function walk(page: Page, key: 'Tab' | 'Shift+Tab'): Promise<string[]> {
  const stops: string[] = [];
  for (let press = 0; press < 80; press += 1) {
    await page.keyboard.press(key);
    const state = await page.evaluate(focusState, key);
    if (state === null) return stops;
    stops.push(state.name);
    expect(state.inView && !state.covered, `${state.name} is in view`).toBe(true);
    expect(state.ringShown, `${state.name} shows its focus`).toBe(true);
  }
  throw new Error(`${key} never left the page: ${stops.join(', ')}`);
}

for (const width of [360, 1440]) {
  test.describe(`at ${width} px`, () => {
    test.use({ viewport: { width, height: 800 } });

    for (const screen of ['/remote', '/activities', '/devices', '/settings']) {
      test(`${screen}: every Tab stop shows its focus and is in view`, async ({ page }) => {
        await open(page, screen);
        const stops = await walk(page, 'Tab');
        // The four tabs are among the stops, before or after the screen.
        for (const tab of ['Remote', 'Activities', 'Devices', 'Settings'])
          expect(stops).toContain(tab);
      });
    }
  });
}

test('moves the focus to the title of a screen opened by keyboard, without a ring', async ({
  page,
}) => {
  await open(page, '/remote');
  const tab = page.getByRole('link', { name: 'Activities', exact: true });
  await tab.focus();
  await expect(tab).not.toHaveCSS('box-shadow', 'none');
  await page.keyboard.press('Enter');
  const title = page.getByRole('heading', { level: 1, name: 'Activities' });
  await expect(title).toBeFocused();
  expect(await title.evaluate((heading) => heading.matches(':focus-visible'))).toBe(true);
  await expect(title).toHaveCSS('box-shadow', 'none');
  await expect(title).toHaveCSS('outline-style', 'none');
});

// Long forms under the sticky top bar, with a save bar: forwards, then back up. At 768 px a
// sub-page keeps the bottom bar, with the save bar stuck above it.
for (const width of [360, 768, 1440]) {
  test.describe(`at ${width} px`, () => {
    test.use({ viewport: { width, height: 800 } });

    for (const screen of ['/devices/2001/settings', '/settings/hub']) {
      for (const textSize of ['100%', '200%'])
        test(`${screen} at ${textSize}: every stop is in view, forwards and backwards`, async ({
          page,
        }) => {
          await open(page, screen, textSize);
          const forwards = await walk(page, 'Tab');
          const backwards = await walk(page, 'Shift+Tab');
          expect(backwards).toEqual(forwards.toReversed());
        });
    }
  });
}

// Sheets rise from the bottom on a phone.
test.describe('at 360 px', () => {
  test.use({ viewport: { width: 360, height: 800 } });

  /** Sheets and dialogs of the four tabs, each opened by keyboard from its button. */
  const dialogs: { screen: string; button: string; name: string }[] = [
    { screen: '/remote', button: 'More keys', name: 'More keys' },
    { screen: '/devices/2001/commands', button: 'Send all', name: 'Send all: TV' },
    { screen: '/devices/2001/commands', button: 'Edit PowerOn', name: 'Edit PowerOn' },
    { screen: '/activities/1001/edit', button: 'More icons', name: 'Icon' },
    { screen: '/settings/users', button: 'Add an account', name: 'Add an account' },
    { screen: '/settings/remotes', button: 'Unpair all', name: 'Unpair every remote?' },
  ];

  async function pressOn(button: Locator): Promise<void> {
    await button.focus();
    await button.press('Enter');
  }

  for (const { screen, button, name } of dialogs) {
    test(`${screen}: ${name} keeps the focus, closes on Escape and gives it back`, async ({
      page,
    }) => {
      await open(page, screen);
      const trigger = page.getByRole('button', { name: button, exact: true });
      await pressOn(trigger);
      const dialog = page.locator(OVERLAYS).filter({ visible: true }).last();
      await expect(dialog).toHaveAccessibleName(name);
      await expect(dialog.locator(':focus')).toHaveCount(1);
      // Round and round: Tab never leaves it.
      for (let press = 0; press < 20; press += 1) {
        await page.keyboard.press('Tab');
        await expect(dialog.locator(':focus')).toHaveCount(1);
      }
      await page.keyboard.press('Escape');
      await expect(dialog).toBeHidden();
      await expect(trigger).toBeFocused();
    });
  }

  test('a menu opens on its first item, moves with the arrows and closes on Escape', async ({
    page,
  }) => {
    await open(page, '/activities');
    const trigger = page.getByRole('button', { name: 'More for Watch TV' });
    await pressOn(trigger);
    const menu = page.getByRole('menu', { name: 'More for Watch TV' });
    const items = menu.getByRole('menuitem');
    await expect(items.first()).toBeFocused();
    await page.keyboard.press('ArrowDown');
    await expect(items.nth(1)).toBeFocused();
    await page.keyboard.press('End');
    await expect(items.last()).toBeFocused();
    await page.keyboard.press('ArrowDown');
    await expect(items.first()).toBeFocused();
    await page.keyboard.press('Escape');
    await expect(menu).toBeHidden();
    await expect(trigger).toBeFocused();
  });

  test('the device tabs move with the arrows, Home and End', async ({ page }) => {
    await open(page, '/devices/2001');
    const tabs = page.getByRole('tablist').first().getByRole('tab');
    await tabs.first().focus();
    await page.keyboard.press('ArrowRight');
    await expect(tabs.nth(1)).toBeFocused();
    await expect(tabs.nth(1)).toHaveAttribute('aria-selected', 'true');
    await page.keyboard.press('Home');
    await expect(tabs.first()).toBeFocused();
    await page.keyboard.press('End');
    await expect(tabs.last()).toBeFocused();
  });

  test('from the Remote tab to a key of the other remote, then to the settings', async ({
    page,
  }) => {
    await open(page, '/remote');
    const edit = page.getByRole('link', { name: 'Edit remotes' });
    await edit.focus();
    await page.keyboard.press('Enter');
    const tabs = page.getByRole('tablist', { name: 'Remotes' }).getByRole('tab');
    await expect(tabs.first()).toHaveAttribute('aria-selected', 'true');
    await tabs.first().focus();

    // The focus stays on the tabs while the remote under them changes, the activity too.
    await page.keyboard.press('ArrowRight');
    await expect(page).toHaveURL(/#\/settings\/remotes\/2\/buttons\/1001$/);
    await expect(tabs.nth(1)).toBeFocused();
    await expect(page.getByLabel('Activity', { exact: true })).toHaveValue('1001');
    const mute = page.getByRole('button', { name: /^Mute:/ });
    await mute.focus();
    await page.keyboard.press('Enter');
    await expect(page.getByRole('dialog').locator(':focus')).toHaveCount(1);
    await page.keyboard.press('Escape');
    await expect(mute).toBeFocused();

    await tabs.nth(1).focus();
    await page.keyboard.press('Home');
    const views = page.getByRole('tablist', { name: 'Edit remotes' }).getByRole('tab');
    await views.first().focus();
    await page.keyboard.press('ArrowRight');
    await expect(views.nth(1)).toBeFocused();
    await expect(page.getByRole('region', { name: 'Remote settings' })).toBeVisible();
  });

  test('a radio group is one Tab stop whose arrows choose', async ({ page }) => {
    await open(page, '/settings/app');
    const group = page.getByRole('radiogroup', { name: 'Theme' });
    const radios = group.getByRole('radio');
    await radios.first().focus();
    await page.keyboard.press('ArrowDown');
    await expect(radios.nth(1)).toBeFocused();
    await expect(radios.nth(1)).toBeChecked();
    await page.keyboard.press('Tab');
    await expect(group.locator(':focus')).toHaveCount(0);
  });
});
