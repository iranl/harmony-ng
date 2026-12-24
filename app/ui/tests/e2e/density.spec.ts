import { expect, test, type Locator, type Page } from '@playwright/test';
import { activityState, fakeHub } from './fake-hub.ts';
import { a11yHub } from './support/a11y-hub.ts';
import { companion, elite, empty, fakeHub as rfHub, rfStatus } from './support/rf-hub.ts';

/** What each window shows at once (docs/UI_DESIGN.md 6.1 and 6.2): the activities, the key map. */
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

async function runningWithTimer(page: Page) {
  const hub = await fakeHub(page, activityState('1001', 2), { more });
  await page.goto('/#/remote');
  hub.send({ type: 'sleep_timer', active: true, activity: '1001', minutes: 30, remainingS: 1500 });
  await expect(page.getByRole('button', { name: 'Off in 25 minutes' })).toBeVisible();
}

/** The text drawn under the icon of a round sleep timer. */
const minutesUnder = (timer: Locator) =>
  timer.evaluate((button) => getComputedStyle(button, '::after').content);

/** What the strip scrolls: its window, how far it is, and whether each end fades. */
const strip = (page: Page) =>
  switcher(page).evaluate((list) => {
    const scroller = list.closest('.strip')!;
    const { left, right } = scroller.getBoundingClientRect();
    const { maskImage } = getComputedStyle(scroller);
    const fades = ['before', 'more'].map((side) => scroller.classList.contains(side));
    return {
      left,
      right,
      at: Math.round(scroller.scrollLeft),
      fades,
      masked: maskImage !== 'none',
    };
  });

/**
 * Whether the element stands clear of both ends of the strip, or of its faded part. One too wide to
 * clear both fades is in the middle, whatever the width of the system's font.
 */
async function clear(page: Page, element: Locator, fade = 0): Promise<boolean> {
  const [{ x, width }, { left, right, fades }] = [await box(element), await strip(page)];
  const margin = Math.min(fade, (right - left - width) / 2);
  return (
    x + 1 >= left + (fades[0] ? margin : 0) && x + width <= right - (fades[1] ? margin : 0) + 1
  );
}

for (const [width, height] of [
  [600, 960],
  [768, 1024],
  [844, 600],
  [1180, 820],
  [1440, 900],
] as const) {
  test(`keeps nine activities on one row that scrolls at ${width}×${height}, the running one in view`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height });
    const hub = await fakeHub(page, activityState('1006', 2), {
      more: [...more, 'Play a game in the bedroom', 'Watch a film with the projector'],
    });
    await page.goto('/#/remote');
    const chips = switcher(page).getByRole('button');
    await expect(chips).toHaveCount(9);
    const running = chips.and(page.locator('[aria-pressed="true"]'));
    await expect.poll(() => clear(page, running, 48)).toBe(true);
    expect((await strip(page)).masked).toBe(true);

    // One row, and the actions after it, whatever it scrolls.
    const { y } = await box(chips.first());
    const powerOff = await box(page.getByRole('button', { name: 'Power Off' }));
    expect(Math.abs(powerOff.y - y)).toBeLessThanOrEqual(1);
    for (const chip of await chips.all()) expect((await box(chip)).y).toBe(y);
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width);

    // By keyboard: each activity stops clear of the fade.
    await chips.first().focus();
    for (const chip of await chips.all()) {
      await expect(chip).toBeFocused();
      await expect.poll(() => clear(page, chip, 48)).toBe(true);
      await page.keyboard.press('Tab');
    }
    await expect(page.getByRole('button', { name: 'Sleep timer' })).toBeFocused();
    await expect.poll(async () => (await strip(page)).fades).toEqual([true, false]);

    // By mouse: the arrow at the faded end, until there is no more that way.
    const back = page.locator('.arrow.start');
    while ((await strip(page)).at > 0) {
      const { at } = await strip(page);
      await back.click();
      await expect.poll(async () => (await strip(page)).at).toBeLessThan(at);
      await page.waitForTimeout(400);
    }
    await expect(back).toHaveCount(0);
    expect((await strip(page)).fades).toEqual([false, true]);

    // Another activity starts: it comes in view.
    hub.send(activityState('1009', 2));
    await expect(running).toHaveText('Watch a film with the projector');
    await expect.poll(() => clear(page, running, 48)).toBe(true);
  });
}

for (const width of [768, 840, 1440]) {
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

    // On the first line of the activities, at least 32 px clear of the row.
    const chips = await switcher(page).getByRole('button').all();
    const [first, sleep, power] = [await box(chips[0]!), await box(timer), await box(powerOff)];
    const middle = ({ y, height }: { y: number; height: number }) => y + height / 2;
    expect(Math.abs(middle(sleep) - middle(first))).toBeLessThanOrEqual(1);
    expect(Math.abs(middle(power) - middle(first))).toBeLessThanOrEqual(1);
    const { right } = await strip(page);
    expect(sleep.x - right).toBeGreaterThanOrEqual(32);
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

for (const [width, height] of [
  [390, 844],
  [844, 390],
] as const) {
  test(`has the sleep timer and one power button in the header, and no bar, at ${width}×${height}`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height });
    await runningWithTimer(page);
    await expect(page.getByRole('region', { name: 'Activities' })).toHaveCount(0);
    await expect(page.getByRole('button', { name: /^(Turn off|Power Off)$/ })).toHaveCount(1);

    // The round button has the minutes under its icon, and keeps its size.
    const timer = page.getByRole('button', { name: 'Off in 25 minutes' });
    expect(await minutesUnder(timer)).toBe('"25′"');
    expect(await box(timer)).toMatchObject({ width: 48, height: 48 });
    await timer.click();
    await expect(page.getByRole('menuitem', { name: 'Cancel the timer' })).toBeInViewport();
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width);
  });
}

test('leaves the activities their room beside a running timer on a tablet held upright', async ({
  page,
}) => {
  await page.setViewportSize({ width: 600, height: 960 });
  await runningWithTimer(page);
  await page.addStyleTag({ content: 'html { font-size: 200%; }' });

  const bar = page.getByRole('region', { name: 'Activities' });
  const timer = bar.getByRole('button', { name: 'Off in 25 minutes' });
  await expect(timer).toHaveText('');
  expect(await minutesUnder(timer)).toBe('"25′"');
  expect(await box(timer)).toMatchObject({ width: 48, height: 48 });
  const { left, right } = await strip(page);
  expect(right - left).toBeGreaterThan(200);
  await expect(bar.getByRole('button', { name: 'Power Off' })).toBeInViewport({ ratio: 1 });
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

// Beside the 88 px rail and the two 24 px gutters; the page is at most 48 px from them.
for (const [width, x, wide] of [
  [600, 112, 464],
  [768, 112, 632],
  [840, 112, 704],
  [1024, 112, 888],
  [1440, 160, 1200],
  [1920, 160, 1200],
  [2560, 160, 1200],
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

test('fills the wide Remote page: the activities to start, the keys under them', async ({
  page,
}) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  const hub = await fakeHub(page);
  await page.goto('/#/remote');
  const tiles = page.getByRole('list', { name: 'Activities', exact: true });
  await expect(tiles).toBeVisible();
  expect((await box(tiles)).width).toBe(1200);

  hub.send(activityState('1001', 2));
  const keypad = page.getByRole('group', { name: 'Keypad' });
  await expect(keypad).toBeVisible();
  expect((await box(keypad)).width).toBe(1200);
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
