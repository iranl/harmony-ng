import { expect, test, type Locator, type Page } from '@playwright/test';
import { activityState, fakeHub } from './fake-hub.ts';
import { a11yHub } from './support/a11y-hub.ts';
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
    // The time left takes the room of the last activity.
    expect(lines.size).toBe(2);
  });
}

for (const width of [840, 1440]) {
  test(`has the sleep timer and Power Off as icons beside the activities at ${width} px`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height: 900 });
    const hub = await fakeHub(page, activityState('1001', 2), { more });
    await page.goto('/#/remote');
    const bar = page.getByRole('region', { name: 'Activities' });
    const timer = bar.getByRole('button', { name: 'Sleep timer' });
    const powerOff = bar.getByRole('button', { name: 'Power Off' });
    for (const [button, name] of [
      [timer, 'Sleep timer'],
      [powerOff, 'Power Off'],
    ] as const) {
      await expect(button).toHaveText('');
      await expect(button).toHaveAttribute('title', name);
    }

    // On the first line of the activities, at least 32 px clear of every one of them.
    const chips = await switcher(page).getByRole('button').all();
    const [first, sleep, power] = [await box(chips[0]!), await box(timer), await box(powerOff)];
    const middle = ({ y, height }: { y: number; height: number }) => y + height / 2;
    expect(Math.abs(middle(sleep) - middle(first))).toBeLessThanOrEqual(1);
    expect(Math.abs(middle(power) - middle(first))).toBeLessThanOrEqual(1);
    // The seven activities fit on one line of a page 1200 px wide.
    expect((await box(chips.at(-1)!)).y === first.y).toBe(width === 1440);
    for (const chip of chips) {
      const { x, width: chipWidth } = await box(chip);
      expect(sleep.x - (x + chipWidth)).toBeGreaterThanOrEqual(32);
    }
    expect(power.x - (sleep.x + sleep.width)).toBeGreaterThanOrEqual(16);

    // Round 40 px buttons, whose hit area is 48 px: 3 px past every edge is still the button.
    for (const [{ x, y, width: w, height: h }, name] of [
      [sleep, 'Sleep timer'],
      [power, 'Power Off'],
    ] as const) {
      expect([w, h]).toEqual([40, 40]);
      for (const point of [
        [x + w / 2, y - 3],
        [x + w / 2, y + h + 3],
        [x - 3, y + h / 2],
        [x + w + 3, y + h / 2],
      ]) {
        const hit = await page.evaluate(
          ([left, top]) => document.elementFromPoint(left!, top!)?.closest('button')?.title,
          point,
        );
        expect(hit).toBe(name);
      }
    }

    // By keyboard, in reading order: the last activity, the timer, Power Off.
    await chips.at(-1)!.focus();
    await page.keyboard.press('Tab');
    await expect(timer).toBeFocused();
    await page.keyboard.press('Tab');
    await expect(powerOff).toBeFocused();
    await page.keyboard.press('Enter');
    await expect.poll(() => hub.posts.at(-1)).toEqual({ path: 'activity-stop', body: {} });
  });
}

for (const textSize of ['100%', '200%']) {
  test(`wraps a long activity name 32 px clear of the actions with text at ${textSize}`, async ({
    page,
  }) => {
    await page.setViewportSize({ width: 840, height: 900 });
    const hub = await fakeHub(page, activityState('1001', 2));
    const name = 'Watch a film with the projector, the big speakers and the lights turned down';
    const activity = { id: '1001', name, type: 'WatchTV', order: 1, deviceIds: [] };
    await page.route('**/api/activities', (route) =>
      route.fulfill({ json: { activities: [activity], currentId: '1001', state: 2 } }),
    );
    await page.goto('/#/remote');
    await page.addStyleTag({ content: `html { font-size: ${textSize}; }` });
    hub.send({
      type: 'sleep_timer',
      active: true,
      activity: '1001',
      minutes: 240,
      remainingS: 14340,
    });
    const timer = page.getByRole('button', { name: 'Off in 239 minutes' });
    await expect(timer).toBeVisible();

    // The name takes all the room there is, so the distance is the bar's gap itself.
    const chip = await box(switcher(page).getByRole('button', { name }));
    expect((await box(timer)).x - (chip.x + chip.width)).toBeCloseTo(32, 0);
  });
}

test('keeps the text of the sleep timer and Power Off on phones and tablets', async ({ page }) => {
  await fakeHub(page, activityState('1001', 2), { more });
  await page.goto('/#/remote');
  const bar = page.getByRole('region', { name: 'Activities' });
  for (const width of [390, 700]) {
    await page.setViewportSize({ width, height: 844 });
    await expect(bar.getByRole('button', { name: 'Sleep timer' })).toHaveText('Sleep timer');
    await expect(bar.getByRole('button', { name: 'Power Off' })).toHaveText('Power Off');
  }
});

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
    expect((await box(activity)).width).toBeLessThanOrEqual(720);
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

/** Where the page's column starts, its width, and how far the page scrolls sideways. */
const column = (page: Page) =>
  page.locator('.shell__frame').evaluate((frame) => {
    const { x, width } = frame.getBoundingClientRect();
    const { scrollWidth, clientWidth } = document.documentElement;
    return { x, width, overflow: scrollWidth - clientWidth };
  });

// Beside the 88 px rail and the two 24 px gutters; the page is in the middle of what is left.
for (const [width, x, wide] of [
  [840, 112, 704],
  [1024, 112, 888],
  [1440, 164, 1200],
  [1920, 404, 1200],
] as const) {
  test(`gives lists and grids up to 1200 px at ${width} px, forms 720 px from the same edge`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height: 900 });
    await a11yHub(page);
    const form = Math.min(wide, 720);
    for (const [path, expected] of [
      ['/remote', wide],
      ['/activities', wide],
      ['/activities/1001/edit', form],
      ['/devices', wide],
      ['/devices/2001', wide],
      ['/devices/2001/controls', wide],
      ['/devices/2001/commands', wide],
      ['/devices/2001/settings', form],
      ['/settings', wide],
      ['/settings/network', form],
      ['/settings/plugins', wide],
      ['/settings/updates', wide],
    ] as const) {
      await page.goto(`/#${path}`);
      await expect.poll(() => column(page), path).toEqual({ x, width: expected, overflow: 0 });
    }
    // The activity bar lines up with the page under it.
    await page.goto('/#/remote');
    const bar = page.getByRole('region', { name: 'Activities' });
    await expect(bar).toBeVisible();
    expect(await box(bar)).toMatchObject({ x, width: wide });
  });
}

for (const [width, height, list, keys] of [
  [390, 844, 358, 358],
  [844, 390, 720, 812],
  [768, 1024, 720, 720],
] as const) {
  test(`leaves the pages as they were at ${width}×${height}`, async ({ page }) => {
    await page.setViewportSize({ width, height });
    await a11yHub(page);
    for (const [path, expected] of [
      ['/activities', list],
      ['/devices/2001', list],
      ['/remote', keys],
    ] as const) {
      await page.goto(`/#${path}`);
      await expect
        .poll(() => column(page), path)
        .toEqual({ x: (width - expected) / 2, width: expected, overflow: 0 });
    }
  });
}

test('gives a window under 480 px high the two columns it had, whatever its width', async ({
  page,
}) => {
  await page.setViewportSize({ width: 1100, height: 450 });
  await a11yHub(page);
  await page.goto('/#/remote');
  await expect.poll(() => column(page)).toEqual({ x: 90, width: 920, overflow: 0 });
});

test('fills the wide Remote page: the activities to start, More keys beside the keypad', async ({
  page,
}) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  const hub = await fakeHub(page);
  await page.goto('/#/remote');
  const tiles = page.getByRole('list', { name: 'Activities', exact: true });
  await expect(tiles).toBeVisible();
  expect((await box(tiles)).width).toBe(1200);

  hub.send(activityState('1001', 2));
  const moreKeys = page.getByRole('complementary', { name: 'More keys' });
  await expect(moreKeys).toBeVisible();
  expect((await box(moreKeys)).width).toBeGreaterThan(440);
});

test('keeps the forms inside wide pages at 720 px', async ({ page }) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  await a11yHub(page);
  await page.goto('/#/settings/plugins');
  await page.getByRole('tab', { name: 'Repositories' }).click();
  const address = page.getByLabel('Repository address');
  await expect(address).toBeVisible();
  expect((await box(address)).width).toBeLessThanOrEqual(720);
});

test('keeps the Bluetooth keyboard and touchpad at 720 px', async ({ page }) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  await fakeHub(page, activityState('1001', 2), { bluetooth: true });
  await page.goto('/#/remote');
  for (const [mode, field] of [
    ['Keyboard', page.getByRole('textbox', { name: 'Text to type' })],
    ['Touchpad', page.getByLabel('Pointer speed')],
  ] as const) {
    await page.getByRole('tab', { name: mode }).click();
    await expect(field).toBeVisible();
    expect((await box(field)).width).toBeLessThanOrEqual(720);
  }
});

for (const path of ['/remote', '/settings/hubs']) {
  test(`has a wrapped app’s connect screen in the middle, 720 px wide, at ${path}`, async ({
    page,
  }) => {
    await page.setViewportSize({ width: 1440, height: 900 });
    await page.addInitScript(() => Object.assign(window, { __TAURI_INTERNALS__: {} }));
    await page.goto(`/#${path}`);
    await expect(page.getByRole('heading', { name: 'Connect to your Hub' })).toBeVisible();
    expect(await column(page)).toEqual({ x: 360, width: 720, overflow: 0 });
  });
}

test('keeps the sign-in card in the middle of a wide window', async ({ page }) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  await a11yHub(page);
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: true, authenticated: false } }),
  );
  await page.goto('/#/settings/network');
  await expect(page.getByLabel('Password', { exact: true })).toBeVisible();
  const { x, width } = await column(page);
  expect(x + width / 2).toBe(88 + (1440 - 88) / 2);
});
