import { expect, test, type Locator, type Page } from '@playwright/test';
import { activityState, completed, fakeHub } from './fake-hub.ts';

/** "Edit web remote" (docs/BUTTON_EDITING_DESIGN.md 2.3 to 2.5), by mouse, touch and keyboard. */
type Hub = Awaited<ReturnType<typeof fakeHub>>;
const saves = (hub: Hub) => hub.posts.filter(({ path }) => path === 'ui-remote-layout');
const sent = (hub: Hub) => hub.posts.filter(({ path }) => path === 'ir-send');
const editor = (page: Page) => page.getByRole('group', { name: 'Edit web remote' });
const keypad = (page: Page) => page.getByRole('group', { name: 'Keypad' });
const box = async (target: Locator) => (await target.boundingBox())!;

const middle = async (target: Locator) => {
  const { x, y, width, height } = await box(target);
  return { x: x + width / 2, y: y + height / 2 };
};
/** The names of the keys in a section, an empty slot as its place. */
const slots = (page: Page, section: string) =>
  page
    .getByRole('region', { name: section })
    .locator('[data-place^="slot-"]')
    .evaluateAll((keys) => keys.map((key) => key.getAttribute('aria-label')!.split(',')[0]));

/** The names of the three places below the arrows. */
const places = (page: Page) =>
  page
    .locator('[data-place^="slot-below-"]')
    .evaluateAll((keys) => keys.map((key) => key.getAttribute('aria-label')!.split(',')[0]));
/** What a save stored for Watch TV. */
const record = (hub: Hub) =>
  (saves(hub).at(-1)!.body as { layouts: Record<string, unknown> }).layouts['web_activity_1001'];

/** Opens the editor from the remote of the running activity. */
async function open(page: Page): Promise<Hub> {
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  await page.getByRole('link', { name: 'Edit web remote' }).click();
  await expect(page.getByRole('button', { name: 'Add a section' })).toBeVisible();
  return hub;
}

test.describe('with a mouse, on a wide window', () => {
  test.use({ viewport: { width: 1440, height: 900 } });

  test('changes a key beside the remote, saves it, and the remote sends it', async ({ page }) => {
    const hub = await open(page);
    // The edit bar takes the place of the activities, so nothing is switched by accident.
    await expect(page.getByRole('region', { name: 'Activities' })).toHaveCount(0);

    const volume = page.getByRole('button', { name: 'Volume up, Amplifier, VolumeUp' });
    await volume.click();
    await expect(page.getByRole('heading', { name: 'Volume up' })).toBeVisible();
    await expect(page.getByRole('dialog')).toHaveCount(0);
    await page.getByRole('button', { name: 'Living Room TV', exact: true }).click();
    await page.getByRole('option', { name: 'VolumeUp', exact: true }).click();
    await expect(page.getByText('Living Room TV › VolumeUp · changed here')).toBeVisible();
    expect([sent(hub), saves(hub)]).toEqual([[], []]);

    await editor(page).getByRole('button', { name: 'Save' }).click();
    await expect(keypad(page)).toBeVisible();
    expect(saves(hub)).toHaveLength(1);
    await keypad(page).getByRole('button', { name: 'Volume up' }).click();
    await expect
      .poll(() => sent(hub).at(-1)?.body)
      .toEqual({ deviceId: '2001', command: 'VolumeUp', live: true });
  });

  test('stays on its activity when everything turns off, and Cancel asks first', async ({
    page,
  }) => {
    const hub = await open(page);
    await page.getByRole('button', { name: 'Mute, Amplifier, Mute' }).click();
    await page.getByLabel('Label').fill('Quiet');
    hub.send(completed('-1'));
    hub.send(activityState('-1', 0));
    await expect(page.getByRole('button', { name: 'Quiet, Amplifier, Mute' })).toBeVisible();

    await editor(page).getByRole('button', { name: 'Cancel' }).click();
    const dialog = page.getByRole('alertdialog', { name: 'Discard changes?' });
    await dialog.getByRole('button', { name: 'Discard' }).click();
    await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
    expect(saves(hub)).toEqual([]);
  });

  test('keeps the keys where the remote has them, selected or not', async ({ page }) => {
    await page.setViewportSize({ width: 1000, height: 900 });
    await fakeHub(page, activityState('1001', 2));
    await page.goto('/#/remote');
    const rows = async (name: (label: string) => string | RegExp) => {
      const tops = await Promise.all(
        ['Rewind', 'Channel up', 'Guide', 'Red', 'Mute', 'Up', 'Home', 'Exit'].map((label) =>
          box(page.getByRole('button', { name: name(label), exact: true })),
        ),
      );
      return tops.map(({ x, y, width }) => [x, y - tops[0]!.y, width].map(Math.round));
    };
    await expect(keypad(page)).toBeVisible();
    const before = await rows((label) => label);
    await page.getByRole('link', { name: 'Edit web remote' }).click();
    await expect(page.getByRole('button', { name: 'Add a section' })).toBeVisible();
    expect(await rows((label) => new RegExp(`^${label},`))).toEqual(before);

    await page.setViewportSize({ width: 1440, height: 900 });
    // The panel takes its column, and the help over the remote goes into it.
    await expect(page.getByRole('heading', { name: 'Nothing selected' })).toBeVisible();
    const mute = page.getByRole('button', { name: 'Mute, Amplifier, Mute' });
    const place = await box(mute);
    await mute.click();
    expect(await box(mute)).toEqual(place);
  });

  test('drags a key to an empty slot or onto another, and Escape puts it back', async ({
    page,
  }) => {
    const hub = await open(page);
    const guide = page.getByRole('button', { name: /^Guide,/ });
    const pick = async (from: Locator, to: Locator) => {
      const [start, end] = [await middle(from), await middle(to)];
      await page.mouse.move(start.x, start.y);
      await page.mouse.down();
      await page.mouse.move(end.x, end.y, { steps: 5 });
    };

    await pick(guide, page.getByRole('button', { name: /^Red,/ }));
    await expect(page.locator('.dragged')).toBeVisible();
    await page.keyboard.press('Escape');
    await expect(page.locator('.dragged')).toHaveCount(0);
    await page.mouse.up();
    expect(await slots(page, 'Other keys')).toEqual(['Guide', 'Info', 'Empty slot', 'Empty slot']);
    await expect(page.getByRole('heading', { name: 'Nothing selected' })).toBeVisible();
    await expect(editor(page).getByRole('button', { name: 'Undo' })).toBeDisabled();

    await pick(guide, page.getByRole('button', { name: /^Red,/ }));
    await page.mouse.up();
    expect(await slots(page, 'Other keys')).toEqual(['Red', 'Info', 'Empty slot', 'Empty slot']);
    expect(await slots(page, 'Colour keys')).toEqual(['Guide', 'Green', 'Yellow', 'Blue']);
    await expect(guide).toBeFocused();
    await expect(page.getByRole('heading', { name: 'Guide' })).toBeVisible();
    await expect(page.getByText('Guide, Colour keys, place 1', { exact: true })).toBeAttached();

    await pick(guide, page.getByRole('button', { name: 'Empty slot, Other keys, place 4' }));
    await page.mouse.up();
    expect(await slots(page, 'Other keys')).toEqual(['Red', 'Info', 'Empty slot', 'Guide']);
    // Outside the grid, a key goes back.
    await pick(guide, page.getByRole('button', { name: /^Up,/ }));
    await page.mouse.up();
    expect(await slots(page, 'Other keys')).toEqual(['Red', 'Info', 'Empty slot', 'Guide']);

    // The places below the arrows take part, in both directions.
    await pick(guide, page.getByRole('button', { name: /^Back,/ }));
    await page.mouse.up();
    expect(await places(page)).toEqual(['Home', 'Guide', 'Exit']);
    expect(await slots(page, 'Other keys')).toEqual(['Red', 'Info', 'Empty slot', 'Back']);
    await expect(guide).toBeFocused();
    await pick(guide, page.getByRole('button', { name: 'Empty slot, Other keys, place 3' }));
    await page.mouse.up();
    expect(await places(page)).toEqual(['Home', 'Empty slot', 'Exit']);
    await pick(
      page.getByRole('button', { name: /^Home,/ }),
      page.locator('[data-place="slot-below-1"]'),
    );
    await page.mouse.up();
    expect(await places(page)).toEqual(['Empty slot', 'Home', 'Exit']);
    for (let undo = 0; undo < 3; undo += 1) await page.keyboard.press('ControlOrMeta+z');
    expect(await places(page)).toEqual(['Home', 'Back', 'Exit']);

    // One step each, and a press without movement still selects.
    await page.keyboard.press('ControlOrMeta+z');
    await page.keyboard.press('ControlOrMeta+z');
    expect(await slots(page, 'Colour keys')).toEqual(['Red', 'Green', 'Yellow', 'Blue']);
    await page.getByRole('button', { name: /^Info,/ }).click();
    await expect(page.getByRole('heading', { name: 'Info' })).toBeVisible();
    expect([sent(hub), saves(hub)]).toEqual([[], []]);
  });
});

test.describe('on a phone, by touch', () => {
  test.use({ viewport: { width: 360, height: 780 }, hasTouch: true, isMobile: true });

  test('edits in a sheet, moves without dragging, and saves the new places', async ({ page }) => {
    const hub = await open(page);
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(360);

    const red = page.getByRole('button', { name: /^Red,/ });
    await red.tap();
    const sheet = page.getByRole('dialog', { name: 'Red' });
    // The colour keys keep theirs.
    await expect(sheet.getByLabel('Style')).toHaveCount(0);
    await sheet.getByRole('button', { name: 'Move later' }).tap();
    await sheet.getByRole('button', { name: 'Close' }).tap();
    await expect(sheet).toHaveCount(0);
    await expect(red).toBeFocused();
    expect((await box(red)).x).toBeGreaterThan(
      (await box(page.getByRole('button', { name: /^Green,/ }))).x,
    );

    await editor(page).getByRole('button', { name: 'Save' }).tap();
    await expect(keypad(page)).toBeVisible();
    const { body } = saves(hub)[0]!;
    const { layouts } = body as { layouts: Record<string, object> };
    expect(Object.keys(layouts).sort()).toEqual(['activity_1001', 'web_activity_1001']);
    expect(layouts.web_activity_1001).toMatchObject({
      sections: expect.arrayContaining([
        expect.objectContaining({
          preset: 'colours',
          keys: [{ key: 'green' }, { key: 'red' }, { key: 'yellow' }, { key: 'blue' }],
        }),
      ]),
    });
  });

  test('drags a key of the grid to a place below the arrows, and saves it there', async ({
    page,
  }) => {
    const hub = await open(page);
    const client = await page.context().newCDPSession(page);
    const finger = (type: 'touchStart' | 'touchMove' | 'touchEnd', at?: { x: number; y: number }) =>
      client.send('Input.dispatchTouchEvent', { type, touchPoints: at ? [at] : [] });
    await page.getByRole('button', { name: /^Exit,/ }).tap();
    const sheet = page.getByRole('dialog', { name: 'Exit' });
    await sheet.getByRole('button', { name: 'Remove' }).tap();
    const free = page.getByRole('button', { name: 'Empty slot, Below the arrows, place 3' });
    await expect(free).toBeFocused();
    await expect(sheet).toHaveCount(0);

    const rewind = page.getByRole('button', { name: /^Rewind,/ });
    // Both in view, clear of the bars, so the page stays still.
    await free.evaluate((key) => key.scrollIntoView({ block: 'center', behavior: 'instant' }));
    await finger('touchStart', await middle(rewind));
    await expect(page.locator('.dragged')).toBeVisible();
    await finger('touchMove', await middle(free));
    await expect(free).toHaveAttribute('data-over', '');
    await finger('touchEnd');
    expect(await places(page)).toEqual(['Home', 'Back', 'Rewind']);
    await expect(rewind).toBeFocused();

    await editor(page).getByRole('button', { name: 'Save' }).tap();
    await expect(keypad(page)).toBeVisible();
    expect(record(hub)).toMatchObject({
      block: { below: [{ key: 'home' }, { key: 'back' }, { key: 'rewind' }] },
    });
  });

  test('leaves the page still under a key held near its end, until the finger goes there', async ({
    page,
  }) => {
    await open(page);
    const client = await page.context().newCDPSession(page);
    const finger = (type: 'touchStart' | 'touchMove' | 'touchEnd', x: number, y: number) =>
      client.send('Input.dispatchTouchEvent', {
        type,
        touchPoints: type === 'touchEnd' ? [] : [{ x, y }],
      });
    const scrolled = () => page.evaluate(() => window.scrollY);
    const rewind = page.getByRole('button', { name: /^Rewind,/ });
    // In the last 120 px of the window, clear of the bars.
    await rewind.evaluate((key) =>
      window.scrollBy({
        top: key.getBoundingClientRect().bottom - window.innerHeight + 85,
        behavior: 'instant',
      }),
    );
    const { x, y } = await middle(rewind);
    expect(y).toBeGreaterThan(page.viewportSize()!.height - 120);
    const before = await scrolled();

    await finger('touchStart', x, y);
    await expect(page.locator('.dragged')).toBeVisible();
    await finger('touchMove', x + 60, y - 4);
    await page.waitForTimeout(300);
    expect(await scrolled()).toBe(before);
    await finger('touchMove', x + 60, y + 30);
    await expect.poll(scrolled).toBeGreaterThan(before + 50);
    await finger('touchEnd', x, y);
  });

  test('drags a key held for a moment, past the end of the window; before, the finger scrolls', async ({
    page,
  }) => {
    await open(page);
    // Real touches: those of `dispatchEvent` neither scroll nor cancel.
    const client = await page.context().newCDPSession(page);
    const finger = (type: string, at?: { x: number; y: number }) =>
      client.send('Input.dispatchTouchEvent', {
        type: type as 'touchStart',
        touchPoints: at ? [at] : [],
      });
    const scrolled = () => page.evaluate(() => window.scrollY);
    const rewind = page.getByRole('button', { name: /^Rewind,/ });
    // Clear of the bars of the editor and of the app.
    const start = async () => {
      await rewind.evaluate((key) => key.scrollIntoView({ block: 'center', behavior: 'instant' }));
      return middle(rewind);
    };
    const { x, y } = await start();
    const before = await scrolled();

    await finger('touchStart', { x, y });
    for (const by of [20, 60, 100, 140]) await finger('touchMove', { x, y: y - by });
    await finger('touchEnd');
    await expect.poll(scrolled).toBeGreaterThan(before + 50);
    await expect(editor(page).getByRole('button', { name: 'Undo' })).toBeDisabled();
    // Until the page stands still, a touch only stops it.
    await expect
      .poll(async () => {
        const at = await scrolled();
        await page.waitForTimeout(150);
        return (await scrolled()) - at;
      })
      .toBe(0);

    await finger('touchStart', await start());
    await expect(page.locator('.dragged')).toBeVisible();
    // At the end of the window the page scrolls under the finger, down to the last sections.
    await finger('touchMove', { x, y: 700 });
    const free = page.getByRole('button', { name: 'Empty slot, On-screen buttons, place 2' });
    await expect.poll(async () => (await middle(free)).y).toBeLessThan(680);
    await finger('touchMove', { x, y: 400 });
    const end = await middle(free);
    await finger('touchMove', end);
    await expect(free).toHaveAttribute('data-over', '');
    await finger('touchEnd');
    expect((await slots(page, 'On-screen buttons'))[1]).toBe('Rewind');
    expect((await slots(page, 'Playback'))[0]).toBe('Empty slot');
    await expect(rewind).toBeFocused();
    await expect(page.getByRole('dialog')).toHaveCount(0);

    // Held and let go in its place, it is selected.
    const at = await middle(rewind);
    await finger('touchStart', at);
    await expect(page.locator('.dragged')).toBeVisible();
    await finger('touchEnd');
    await expect(page.getByRole('dialog', { name: 'Rewind' })).toBeVisible();
  });

  test('keeps the edit bar in view, and what has the focus clear of it, at 200 % text', async ({
    page,
  }) => {
    await open(page);
    await page.addStyleTag({ content: 'html { font-size: 200%; }' });
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(360);
    await page.getByRole('button', { name: 'Back to the default' }).scrollIntoViewIfNeeded();
    await expect(editor(page).getByRole('button', { name: 'Save' })).toBeInViewport();
    const up = page.getByRole('button', { name: /^Up,/ });
    await up.focus();
    const bar = await box(editor(page));
    expect((await box(up)).y).toBeGreaterThanOrEqual(bar.y + bar.height);
  });
});

test.describe('by keyboard alone', () => {
  test.use({ viewport: { width: 1440, height: 900 } });

  test('selects, changes, undoes and saves, and the arrow keys send nothing', async ({ page }) => {
    const hub = await open(page);
    const mute = page.getByRole('button', { name: 'Mute, Amplifier, Mute' });
    await mute.focus();
    await page.keyboard.press('ArrowUp');
    await page.keyboard.press('Enter');
    await expect(page.getByRole('heading', { name: 'Mute' })).toBeFocused();
    await page.keyboard.press('Escape');
    await expect(mute).toBeFocused();

    await page.keyboard.press('Enter');
    const search = page.getByRole('combobox', { name: 'Search commands' });
    while (!(await search.evaluate((field) => field === document.activeElement)))
      await page.keyboard.press('Tab');
    await page.keyboard.type('hdmi');
    await page.keyboard.press('Enter');
    const changed = page.getByRole('button', { name: 'InputHdmi1, Amplifier, InputHdmi1' });
    await expect(changed).toBeVisible();
    // In the search, Ctrl+Z is the field's own.
    await page.keyboard.press('Escape');
    await expect(changed).toBeFocused();
    await page.keyboard.press('ControlOrMeta+z');
    await expect(mute).toBeVisible();
    await page.keyboard.press('ControlOrMeta+Shift+z');
    await expect(changed).toBeVisible();

    await editor(page).getByRole('button', { name: 'Save' }).focus();
    await page.keyboard.press('Enter');
    await expect(keypad(page)).toBeVisible();
    expect(saves(hub)).toHaveLength(1);
    expect(sent(hub)).toEqual([]);
  });
});

test('fills and empties the places below the arrows by keyboard alone', async ({ page }) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  const hub = await open(page);
  const tabTo = async (target: Locator) => {
    for (let press = 0; press < 60; press += 1) {
      if (await target.evaluate((element) => element === document.activeElement)) return;
      await page.keyboard.press('Tab');
    }
    await expect(target).toBeFocused();
  };
  await page.getByRole('button', { name: /^Down,/ }).focus();
  await page.keyboard.press('Tab');
  await expect(page.getByRole('button', { name: /^Home,/ })).toBeFocused();
  await page.keyboard.press('Enter');
  await tabTo(page.getByRole('button', { name: 'Remove', exact: true }));
  await page.keyboard.press('Enter');
  const free = page.getByRole('button', { name: 'Empty slot, Below the arrows, place 1' });
  await expect(free).toBeFocused();

  // Guide goes there from its panel.
  await tabTo(page.getByRole('button', { name: /^Guide,/ }));
  await page.keyboard.press('Enter');
  const section = page.getByLabel('Section', { exact: true });
  await tabTo(section);
  await section.press('B');
  await expect(section).toHaveValue('below');
  expect(await places(page)).toEqual(['Guide', 'Back', 'Exit']);
  await expect(page.getByText('Guide, Below the arrows, place 1', { exact: true })).toBeAttached();
  await page.keyboard.press('Escape');
  await expect(page.getByRole('button', { name: /^Guide,/ })).toBeFocused();

  await page.keyboard.press('ControlOrMeta+z');
  await page.keyboard.press('ControlOrMeta+z');
  expect(await places(page)).toEqual(['Home', 'Back', 'Exit']);
  await page.keyboard.press('ControlOrMeta+Shift+z');
  await editor(page).getByRole('button', { name: 'Save' }).focus();
  await page.keyboard.press('Enter');
  await expect(keypad(page)).toBeVisible();
  expect(record(hub)).toMatchObject({ block: { below: [null, { key: 'back' }, { key: 'exit' }] } });
  expect(sent(hub)).toEqual([]);
});

test('keeps the level of a slider as it is typed, a decimal and one out of range', async ({
  page,
}) => {
  const hub = await fakeHub(page, activityState('1001', 2));
  const lamp = {
    id: '21',
    name: 'Lounge',
    type: 'HomeAssistant',
    commands: [{ name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } }],
  };
  const keys = [{ deviceId: '21', command: 'Brightness' }];
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices: [lamp] } }));
  await page.route('**/api/ui-remote-layout', (route) =>
    route.request().method() === 'GET'
      ? route.fulfill({ json: { layouts: { web_activity_1001: { sections: [{ keys }] } } } })
      : route.fallback(),
  );
  await page.goto('/#/remote/edit/1001');
  await page.getByRole('button', { name: 'Brightness, Lounge, Brightness' }).click();
  const level = page.getByRole('spinbutton', { name: 'Value (%)' });

  await level.pressSequentially('150');
  await expect(level).toHaveValue('150');
  await expect(page.getByText(/^A percentage from 0 to 100/)).toBeVisible();
  await level.press('ControlOrMeta+a');
  await level.pressSequentially('12.5');
  await expect(level).toHaveValue('12.5');
  await page.keyboard.press('Escape');
  await editor(page).getByRole('button', { name: 'Save' }).click();
  await expect
    .poll(() => saves(hub).at(-1)?.body)
    .toMatchObject({
      layouts: { web_activity_1001: { sections: [{ keys: [{ ...keys[0], value: 0.125 }] }] } },
    });
});

test('refuses the editor to the user role by its address', async ({ page }) => {
  await fakeHub(page, activityState('1001', 2));
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({
      json: {
        ok: true,
        auth_enabled: true,
        authenticated: true,
        user: { username: 'kid', role: 'user' },
      },
    }),
  );
  await page.goto('/#/remote/edit/1001');
  await expect(page.getByText(/admin/i).first()).toBeVisible();
  await expect(page.getByRole('button', { name: 'Save' })).toHaveCount(0);
});
