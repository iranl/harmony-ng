import { expect, test, type Locator, type Page } from '@playwright/test';
import { activityState, fakeHub } from './fake-hub.ts';
import { companion, elite, empty, fakeHub as rfHub, rfStatus } from './support/rf-hub.ts';

/** What a desktop window shows at once (docs/UI_DESIGN.md 6.1): every activity, the key map. */
const more = ['Play Xbox', 'Watch a Movie', 'Radio', 'PlayStation 5', 'Apple TV'];
const switcher = (page: Page) => page.getByRole('region', { name: 'Activities' }).getByRole('list');
/** 1440 × 900, then a MacBook Pro 14" and 16" at their default sizes, in both themes. */
const desktops = [
  { width: 1440, height: 900 },
  { width: 1512, height: 982 },
  { width: 1728, height: 1117 },
].flatMap((size) => (['light', 'dark'] as const).map((colorScheme) => ({ ...size, colorScheme })));
type Desktop = (typeof desktops)[number];
const named = ({ width, height, colorScheme }: Desktop) => `${width}×${height} ${colorScheme}`;

async function desktop(page: Page, { width, height, colorScheme }: Desktop) {
  await page.setViewportSize({ width, height });
  await page.emulateMedia({ colorScheme });
}

async function box(locator: Locator) {
  return (await locator.boundingBox())!;
}

/** Whether the element is drawn whole inside the container and the window, to a pixel. */
async function shownWhole(page: Page, element: Locator, container: Locator): Promise<boolean> {
  const [inner, outer] = [await box(element), await box(container)];
  const { width, height } = page.viewportSize()!;
  return (
    inner.x + 1 >= Math.max(outer.x, 0) &&
    inner.y + 1 >= Math.max(outer.y, 0) &&
    inner.x + inner.width <= Math.min(outer.x + outer.width, width) + 1 &&
    inner.y + inner.height <= Math.min(outer.y + outer.height, height) + 1
  );
}

async function runningWithTimer(page: Page) {
  const hub = await fakeHub(page, activityState('1001', 2), { more });
  await page.goto('/#/remote');
  hub.send({ type: 'sleep_timer', active: true, activity: '1001', minutes: 30, remainingS: 1500 });
  await expect(page.getByRole('button', { name: 'Off in 25 minutes' })).toBeVisible();
}

for (const size of desktops) {
  test(`shows every activity at once at ${named(size)}, the sleep timer included`, async ({
    page,
  }) => {
    await desktop(page, size);
    await runningWithTimer(page);

    const chips = switcher(page).getByRole('button');
    await expect(chips).toHaveCount(7);
    const lines = new Set<number>();
    for (const chip of await chips.all()) {
      expect(await shownWhole(page, chip, switcher(page))).toBe(true);
      lines.add((await box(chip)).y);
    }
    // On lines as wide as the bar, not in the narrow room the actions leave beside them.
    expect(lines.size).toBe(2);
  });
}

test('keeps the activities on one line that scrolls on a phone, each one within reach', async ({
  page,
}) => {
  await page.setViewportSize({ width: 360, height: 780 });
  await runningWithTimer(page);

  const chips = await switcher(page).getByRole('button').all();
  const top = (await box(chips[0]!)).y;
  for (const chip of chips) {
    expect((await box(chip)).y).toBe(top);
    await chip.scrollIntoViewIfNeeded();
    expect(await shownWhole(page, chip, switcher(page))).toBe(true);
  }
});

for (const size of desktops) {
  test(`puts the remote picture beside the key map’s controls and key at ${named(size)}`, async ({
    page,
  }) => {
    await desktop(page, size);
    await rfHub(page);
    await page.goto('/#/settings/remotes/1/buttons');

    const picture = page.getByRole('group', { name: 'Remote keys' }).first();
    const activity = page.getByLabel('Activity', { exact: true });
    const editKey = page.getByRole('button', { name: 'Edit key' });
    await expect(editKey).toBeVisible();

    const remote = await box(picture);
    expect(remote.width).toBeLessThanOrEqual(280);
    expect(remote.x + remote.width).toBeLessThan((await box(activity)).x);
    // Both in the window as the page opens, above its Save bar.
    const saveBar = await box(page.getByRole('button', { name: 'Save to the Hub' }));
    for (const control of [activity, editKey]) {
      const { y, height } = await box(control);
      expect(y + height).toBeLessThan(saveBar.y);
    }
    // No empty row, and so no row gap, under the two columns of a remote without typing keys.
    const rows = await page
      .locator('.columns')
      .evaluate((grid) => getComputedStyle(grid).gridTemplateRows.split(' ').length);
    expect(rows).toBe(2);
  });
}

test('keeps the key map’s controls above the remote picture on a phone, 16 px apart', async ({
  page,
}) => {
  await page.setViewportSize({ width: 390, height: 844 });
  await rfHub(page);
  await page.goto('/#/settings/remotes/1/buttons');

  const hint = page.getByText('Press a key on the remote to find it here.');
  const picture = page.getByRole('group', { name: 'Remote keys' }).first();
  await expect(picture).toBeVisible();
  // Both read together, once the page has settled (its banners come as the Hub answers).
  const gap = async () => {
    const [above, remote] = await Promise.all([box(hint), box(picture)]);
    return remote.y - (above.y + above.height);
  };
  await expect.poll(gap).toBeCloseTo(16, 0);
});

test('lays a Smart Keyboard’s typing keys under both columns on a desktop window', async ({
  page,
}) => {
  const keyboard = { ...companion, model: 'smart_keyboard' };
  await page.setViewportSize({ width: 1440, height: 900 });
  await rfHub(page, {
    status: rfStatus({ slots: [elite, keyboard, empty(3), empty(4), empty(5), empty(6)] }),
  });
  await page.goto('/#/settings/remotes/2/buttons');

  const remote = await box(page.getByRole('group', { name: 'Remote keys' }));
  const typing = await box(page.getByRole('group', { name: 'Keyboard' }));
  const activity = await box(page.getByLabel('Activity', { exact: true }));
  expect(typing.y).toBeGreaterThan(remote.y + remote.height);
  expect(typing.x + typing.width).toBeGreaterThan(activity.x);
});
