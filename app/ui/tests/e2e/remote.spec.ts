import { expect, test, type Locator, type Page } from '@playwright/test';
import {
  deviceStateOnFixture,
  deviceStateUnknownFixture,
} from '../../src/test/fixtures/deviceState.ts';
import { rfStatusFixture } from '../../src/test/fixtures/rfStatus.ts';
import { activityState, completed, fakeHub, step } from './fake-hub.ts';

const banner = (page: Page) => page.getByRole('region', { name: 'Activities' });
const cards = (page: Page) => page.getByRole('list', { name: 'Activities' });

test('starts an activity from a card, shows its steps and the next request, then cancels', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/remote');

  await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
  // The name alone: the devices are in the list below.
  await expect(cards(page).getByRole('button', { name: /Watch TV/ })).toHaveText('Watch TV');
  await cards(page)
    .getByRole('button', { name: /Watch TV/ })
    .click();
  await expect
    .poll(() => hub.posts)
    .toEqual([{ path: 'activity-start', body: { activity: '1001' } }]);
  await expect(page.getByRole('heading', { name: 'Starting Watch TV…' })).toBeVisible();

  hub.send(
    activityState('-1', 1),
    step('1001', 1, 3, 'Living Room TV PowerOn'),
    step('1001', 2, 3, 'Amplifier PowerOn'),
  );
  await expect(page.getByText('Step 2 of 3', { exact: true })).toBeVisible();
  await expect(page.getByRole('list', { name: 'Steps' }).getByRole('listitem')).toHaveCount(2);

  hub.answers['activity-start'] = { success: true, state: 'queued' };
  await banner(page).getByRole('button', { name: 'Listen to Music' }).click();
  hub.send(activityState('-1', 1, '1002'));
  await expect(page.getByText('Next: Listen to Music', { exact: true })).toBeVisible();

  await page.getByRole('button', { name: 'Cancel' }).click();
  await expect.poll(() => hub.posts.at(-1)).toEqual({ path: 'activity-cancel', body: {} });
  hub.send(activityState('-1', 0));
  await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
  await expect(page.getByText('Next: Listen to Music')).toHaveCount(0);
});

test('a failed step offers Retry, Fix and Stop; Power Off acts at once', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/remote');

  await banner(page).getByRole('button', { name: 'Watch TV' }).click();
  hub.send(
    activityState('-1', 1),
    step('1001', 1, 2, 'Living Room TV PowerOn'),
    step('1001', 2, 2, 'Amplifier InputHdmi1', -6),
    activityState('1001', 2),
    completed('1001', 1),
  );

  const failure = page.getByRole('alert').filter({ hasText: 'not sent' });
  await expect(failure).toHaveText('1 step of Watch TV was not sent.');
  await expect(page.getByText('Amplifier InputHdmi1 · Unknown command')).toBeVisible();
  await expect(page.getByRole('button', { name: 'Retry' })).toBeVisible();
  await expect(page.getByRole('link', { name: 'Fix' })).toHaveAttribute(
    'href',
    '#/activities/1001/edit',
  );
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible();

  // The failure's Stop comes before the Stop key of the remote's More keys.
  await page.getByRole('button', { name: 'Stop' }).first().click();
  await expect.poll(() => hub.posts.at(-1)).toEqual({ path: 'activity-stop', body: {} });
  await expect(page.getByRole('dialog')).toHaveCount(0);
  await expect(page.getByRole('heading', { name: 'Turning off…' })).toBeVisible();

  hub.send(activityState('1001', 3), step('-1', 1, 1, 'Living Room TV PowerOff'));
  hub.send(activityState('-1', 0), completed('-1'));
  await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
  await expect(banner(page).getByRole('button', { name: 'Power Off' })).toBeDisabled();
});

test('sets, shows and cancels the sleep timer of the running activity', async ({ page }) => {
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');

  await banner(page).getByRole('button', { name: 'Sleep timer' }).click();
  await page.getByRole('menuitem', { name: '30 minutes' }).click();
  await expect
    .poll(() => hub.posts.at(-1))
    .toEqual({ path: 'sleep-timer', body: { minutes: 30, activity: '1001' } });

  const timer = {
    type: 'sleep_timer',
    active: true,
    activity: '1001',
    minutes: 30,
    endsAt: 1800,
    remainingS: 1800,
    reason: 'started',
  };
  hub.send(timer);
  await banner(page).getByRole('button', { name: 'Off in 30 minutes' }).click();
  await page.getByRole('menuitem', { name: 'Cancel the timer' }).click();
  await expect
    .poll(() => hub.posts.at(-1))
    .toEqual({ path: 'sleep-timer', body: { minutes: 0, activity: '1001' } });
});

test('a Hub out of reach leaves the state unknown and the controls disabled, then recovers', async ({
  page,
}) => {
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible();

  hub.cut();
  await expect(page.getByRole('heading', { name: 'State unknown' })).toBeVisible();
  await expect(page.getByText('Hub unreachable')).toBeVisible({ timeout: 20_000 });
  await expect(cards(page).getByRole('button', { name: /Watch TV/ })).toBeDisabled();
  await expect(banner(page).getByRole('button', { name: 'Power Off' })).toBeDisabled();

  hub.restore(activityState('1002', 2));
  await page.getByRole('button', { name: 'Retry' }).click();
  await expect(page.getByRole('heading', { name: 'Listen to Music' })).toBeVisible();
  await expect(banner(page).getByRole('button', { name: 'Power Off' })).toBeEnabled();
});

test('keeps the Remote state across tabs and Back, without reading it again', async ({ page }) => {
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible();

  await page
    .getByRole('navigation', { name: 'Primary' })
    .getByRole('link', { name: 'Devices' })
    .click();
  await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();
  await expect(banner(page)).toHaveCount(0);
  // Away from the Remote tab, the banner carries the transition, also where it has no activities.
  hub.send(activityState('1001', 1), step('1002', 1, 2, 'Amplifier PowerOn'));
  await expect(banner(page).getByText('Starting Listen to Music…')).toBeVisible();
  await expect(banner(page).getByText('Step 1 of 2 · Amplifier PowerOn')).toBeVisible();
  hub.send(activityState('1001', 2), completed('1002'));

  await page.goBack();
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible();
  expect(hub.reads()).toBe(1);
});

const keypad = (page: Page) => page.getByRole('group', { name: 'Keypad' });
const irSends = (hub: Awaited<ReturnType<typeof fakeHub>>) =>
  hub.posts.filter(({ path }) => path === 'ir-send').map(({ body }) => body);

test('Signature Glass OK shows a captured press even without :active', async ({ page }) => {
  await page.addInitScript(() => localStorage.setItem('harmony-ng.theme', 'signature-glass'));
  await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  const ok = keypad(page).getByRole('button', { name: 'OK', exact: true });
  const gradient = () => ok.evaluate((key) => getComputedStyle(key, '::before').opacity);
  await expect(ok).toBeEnabled();
  await expect.poll(gradient).toBe('1');
  // Synthetic pointer events exercise RemoteKey without setting the browser's :active flag.
  await ok.dispatchEvent('pointerdown', { pointerType: 'touch', button: 0 });
  await expect.poll(gradient).toBe('0');
  await ok.dispatchEvent('pointercancel', { pointerType: 'touch' });
  await expect.poll(gradient).toBe('1');
});

test('sends the running activity keys: on release, held to repeat, nothing when slid off', async ({
  page,
}) => {
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  await keypad(page).getByRole('button', { name: 'OK' }).click();
  await expect
    .poll(() => irSends(hub))
    .toEqual([{ deviceId: '2001', command: 'Select', live: true }]);
  await expect(page.getByRole('status').filter({ hasText: '→' })).toHaveText(
    'OK → Living Room TV · Select',
  );

  // Held for a second: pressed after 400 ms, held while down, let go.
  const volumeUp = keypad(page).getByRole('button', { name: 'Volume up' });
  await volumeUp.hover();
  await page.mouse.down();
  await page.waitForTimeout(1000);
  await page.mouse.up();
  const actions = () => irSends(hub).map((body) => (body as { action?: string }).action);
  await expect.poll(() => actions().at(-1)).toBe('release');
  // A hold every 180 ms after the press; how many fit in the second depends on the machine.
  expect(actions().slice(0, 2)).toEqual([undefined, 'press']);
  expect(actions().slice(2, -1)).toEqual(Array(actions().length - 3).fill('hold'));
  expect(actions().length - 3).toBeGreaterThanOrEqual(2);

  // A click is one tap, so network latency cannot stretch it.
  const held = irSends(hub).length;
  await volumeUp.click();
  await expect
    .poll(() => irSends(hub).slice(held))
    .toEqual([{ deviceId: '2002', command: 'VolumeUp', live: true }]);

  // A press that slides off the key sends nothing.
  const sent = irSends(hub).length;
  await keypad(page).getByRole('button', { name: 'Back' }).hover();
  await page.mouse.down();
  await page.mouse.move(0, 0, { steps: 5 });
  await page.mouse.up();
  await page.waitForTimeout(300);
  expect(irSends(hub)).toHaveLength(sent);
});

test('switches activity from its name and turns it off with Power on a phone', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 844 });
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  await expect(page.getByText('Living Room TV, Amplifier')).toBeVisible();

  await page.getByRole('heading', { name: 'Watch TV' }).getByRole('button').click();
  await page
    .getByRole('dialog', { name: 'Switch activity' })
    .getByRole('button', { name: /Listen to Music/ })
    .click();
  await expect
    .poll(() => hub.posts.at(-1))
    .toEqual({
      path: 'activity-start',
      body: { activity: '1002' },
    });

  hub.send(activityState('1001', 1), activityState('1002', 2), completed('1002'));
  await expect(page.getByRole('heading', { name: 'Listen to Music' })).toBeVisible();
  await page.getByRole('button', { name: 'Turn off' }).click();
  await expect.poll(() => hub.posts.at(-1)).toEqual({ path: 'activity-stop', body: {} });
});

for (const [width, height] of [
  [1440, 900],
  [1024, 768],
  [768, 1024],
] as const)
  test(`leaves the header to the activity bar at ${width}x${height}, with the buttons beside the name`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height });
    await fakeHub(page, activityState('1001', 2));
    await page.goto('/#/remote');
    const box = async (target: Locator) => (await target.boundingBox())!;

    // The bar names the running activity and turns it off; its name alone is over the keys.
    await expect(banner(page).getByRole('button', { name: 'Watch TV' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    await expect(banner(page).getByRole('button', { name: 'Power Off' })).toBeEnabled();
    const name = page.getByRole('heading', { level: 1, name: 'Watch TV' });
    await expect(name).toHaveCSS('font-size', '20px');
    await expect(name.getByRole('button')).toHaveCount(0);
    await expect(page.getByRole('button', { name: 'Turn off' })).toHaveCount(0);

    // The name and the buttons of the remote are one row, the keys right under it, from the same
    // left edge to the bar's right one.
    const more = page.getByRole('button', { name: 'More keys' });
    const edit = page.getByRole('link', { name: 'Edit web remote' });
    const [bar, title, keys] = [await box(banner(page)), await box(name), await box(keypad(page))];
    const [first, last] = [await box(more), await box(edit)];
    expect(first.y - (bar.y + bar.height)).toBeLessThanOrEqual(16);
    expect(keys.y - (first.y + first.height)).toBeLessThanOrEqual(16);
    expect(Math.abs(title.y + title.height / 2 - (first.y + first.height / 2))).toBeLessThan(1);
    expect(last.y).toBe(first.y);
    expect([title.x, keys.x]).toEqual([bar.x, bar.x]);
    expect(last.x + last.width).toBeCloseTo(bar.x + bar.width, 0);
    if (width >= 840) expect(keys.y + keys.height).toBeLessThanOrEqual(height);
    for (const [button, text] of [
      [more, 'More keys'],
      [edit, 'Edit web remote'],
    ] as const) {
      await expect(button).toHaveCount(1);
      await expect(button).toHaveText('');
      await expect(button).toHaveAttribute('title', text);
      expect(await box(button)).toMatchObject({ width: 48, height: 48 });
    }

    // Tab goes along the row, then to the keypad; More keys gives the focus back.
    await more.focus();
    await page.keyboard.press('Tab');
    await expect(edit).toBeFocused();
    await page.keyboard.press('Tab');
    await expect(keypad(page)).toBeFocused();
    await more.press('Enter');
    await expect(page.getByRole('dialog', { name: 'More keys' })).toBeVisible();
    await page.keyboard.press('Escape');
    await expect(more).toBeFocused();
  });

for (const width of [360, 768, 1024, 1440]) {
  test(`shows the live state of the activity’s devices above the keypad at ${width} px`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height: 900 });
    const hub = await fakeHub(page, activityState('1001', 2));
    await page.goto('/#/remote');
    await expect(page.getByRole('button', { name: 'More keys' })).toBeVisible();
    const strips = page.getByRole('list', { name: /^Device state/ });
    await expect(strips).toHaveCount(0);

    const tv = { ...deviceStateOnFixture, device: '2001', input: 'HDMI 2 (the streaming box)' };
    hub.send({
      type: 'device_state',
      devices: [tv, { ...deviceStateUnknownFixture, device: '2002' }],
    });
    await expect(strips).toHaveCount(2);
    await expect(strips.nth(0).getByRole('listitem')).toHaveText([
      'Living Room TV · On',
      'HDMI 2 (the streaming box)',
      'Vol 35',
      'Playing',
      'Example App',
    ]);
    await expect(strips.nth(1).getByRole('listitem')).toHaveText(['Amplifier · State unknown']);
    const keypadTop = (await keypad(page).boundingBox())!.y;
    for (const strip of await strips.all()) {
      const { y, height } = (await strip.boundingBox())!;
      expect(y + height).toBeLessThan(keypadTop);
    }
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width);

    hub.send({
      type: 'device_state',
      devices: [
        { ...tv, power: 'off', input: null },
        { device: '2002', removed: true },
      ],
    });
    await expect(strips).toHaveCount(1);
    await expect(strips.getByRole('listitem')).toHaveText(['Living Room TV · Off']);
  });
}

test('keeps the state of four devices on one row on a phone, with the whole keypad in view', async ({
  page,
}) => {
  await page.setViewportSize({ width: 390, height: 844 });
  const hub = await fakeHub(page, activityState('1001', 2));
  const devices = ['TV', 'Receiver', 'Player', 'Console'].map((name, index) => ({
    id: `300${index}`,
    name,
    type: 'IR',
    commands: [{ name: 'Select' }, { name: 'VolumeUp' }],
  }));
  const deviceIds = devices.map(({ id }) => id);
  const activity = { id: '1001', name: 'Watch TV', type: 'WatchTV', order: 1, deviceIds };
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/activities', (route) =>
    route.fulfill({ json: { activities: [activity], currentId: '1001', state: 2 } }),
  );
  await page.goto('/#/remote');
  await expect(keypad(page)).toBeVisible();
  hub.send({
    type: 'device_state',
    devices: deviceIds.map((device) => ({ ...deviceStateOnFixture, device })),
  });
  const states = page.getByRole('group', { name: 'Device state' });
  await expect(states.getByRole('list')).toHaveCount(4);

  const box = async (target: Locator) => (await target.boundingBox())!;
  expect((await box(states)).height).toBeLessThanOrEqual(32);
  const keys = await box(keypad(page));
  const tabs = await box(page.getByRole('navigation'));
  expect(keys.y + keys.height).toBeLessThanOrEqual(tabs.y);
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(390);

  // The row fades at its end while there is more, except under the keyboard's focus ring.
  await expect(states).toHaveCSS('mask-image', /linear-gradient/);

  // The keyboard reaches the row and scrolls it to the last device.
  const last = states.getByText('Example App').last();
  await expect(last).not.toBeInViewport();
  await page.getByRole('button', { name: 'Turn off' }).focus();
  await page.keyboard.press('Tab');
  await expect(states).toBeFocused();
  await expect(states).toHaveCSS('mask-image', 'none');
  for (let press = 0; press < 40; press += 1) await page.keyboard.press('ArrowRight');
  await expect(last).toBeInViewport();
  await states.blur();
  // At the end of the row, only its start fades.
  await expect(states).toHaveClass(/before/);
  await expect(states).not.toHaveClass(/more/);

  // A strip that comes back starts at its beginning, so it fades again.
  hub.send({
    type: 'device_state',
    devices: deviceIds.map((device) => ({ device, removed: true })),
  });
  await expect(states).toHaveCount(0);
  hub.send({
    type: 'device_state',
    devices: deviceIds.map((device) => ({ ...deviceStateOnFixture, device })),
  });
  await expect(states).toHaveCSS('mask-image', /linear-gradient/);
});

for (const [width, height] of [
  [360, 740],
  [768, 1024],
  [1440, 900],
] as const)
  test(`restarts the running activity at ${width}x${height}, once confirmed`, async ({ page }) => {
    await page.setViewportSize({ width, height });
    const hub = await fakeHub(page, activityState('1001', 2), {
      capabilities: ['activity_help_fix', 'activity_restart'],
    });
    await page.goto('/#/remote');
    const restart = page.getByRole('button', { name: 'Restart' });
    const box = async (target: Locator) => (await target.boundingBox())!;
    const [button, fix] = [
      await box(restart),
      await box(page.getByRole('button', { name: 'Fix it' })),
    ];
    if (width < 600) {
      // After the keys with its text, on the row of More keys.
      const more = await box(page.getByRole('button', { name: 'More keys' }));
      await expect(restart).toHaveText('Restart');
      expect(button.y).toBe(more.y);
      expect(button.x).toBeGreaterThan(more.x + more.width);
    } else {
      expect(button).toMatchObject({ y: fix.y, width: 48, height: 48 });
      expect(fix.x - (button.x + button.width)).toBe(4);
    }

    await restart.click();
    const dialog = page.getByRole('dialog', { name: 'Restart Watch TV?' });
    await dialog.getByRole('button', { name: 'Cancel' }).click();
    await expect(restart).toBeFocused();
    expect(hub.posts).toEqual([]);
    await restart.click();
    await dialog.getByRole('button', { name: 'Restart' }).click();
    await expect
      .poll(() => hub.posts)
      .toEqual([{ path: 'activity-restart', body: { activity: '1001' } }]);
  });

test('gives a long name a line of its own over the buttons with large text', async ({ page }) => {
  await page.setViewportSize({ width: 600, height: 960 });
  await fakeHub(page, activityState('1003', 2), { more: ['Watch a film with the projector'] });
  await page.goto('/#/remote');
  await page.addStyleTag({ content: 'html { font-size: 200%; }' });
  const title = page.getByRole('heading', { level: 1, name: 'Watch a film with the projector' });
  await expect(title).toBeVisible();
  const name = (await title.boundingBox())!;
  const edit = (await page.getByRole('link', { name: 'Edit web remote' }).boundingBox())!;
  expect(edit.y).toBeGreaterThanOrEqual(name.y + name.height);
  expect(edit.x + edit.width).toBeCloseTo(600 - 24, 0);
});

for (const [width, height, textSize] of [
  [600, 960, '200%'],
  [768, 1024, '100%'],
  [1440, 900, '100%'],
] as const)
  test(`has Edit remotes beside “Everything’s off” at ${width}x${height}, text at ${textSize}`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height });
    const hub = await fakeHub(page, activityState('-1', 0));
    await page.goto('/#/remote');
    await page.addStyleTag({ content: `html { font-size: ${textSize}; }` });
    const title = page.getByRole('heading', { level: 1, name: 'Everything’s off' });
    await expect(title).toBeVisible();
    hub.send(rfStatusFixture);

    const edit = page.getByRole('link', { name: 'Edit remotes' });
    await expect(edit).toHaveCount(1);
    await expect(edit).toHaveAttribute('title', 'Edit remotes');
    const [bar, name, button] = [
      (await banner(page).boundingBox())!,
      (await title.boundingBox())!,
      (await edit.boundingBox())!,
    ];
    expect(button).toMatchObject({ y: name.y, width: 48, height: 48 });
    expect(button.x).toBeGreaterThanOrEqual(name.x + name.width);
    expect(button.x + 48).toBeCloseTo(bar.x + bar.width, 0);
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width);

    // Before the activities, as on a running one it is before the keys.
    await edit.focus();
    await page.keyboard.press('Tab');
    await expect(cards(page).last().getByRole('button').first()).toBeFocused();
    await edit.press('Enter');
    await expect(page.getByRole('heading', { level: 1 })).toBeFocused();
  });

for (const home of ['standard', 'classic'])
  test(`always shows the running activity’s name and a way to turn it off, ${home} home`, async ({
    page,
  }) => {
    await page.addInitScript(
      (layout) => localStorage.setItem('harmony-ng.home-layout', layout),
      home,
    );
    await fakeHub(page, activityState('1001', 2));
    await page.goto('/#/remote');
    await expect(keypad(page)).toBeVisible();

    // A phone, a tablet, a phone on its side, then two Expanded windows.
    for (const [width, height] of [
      [390, 844],
      [839, 1000],
      [844, 390],
      [840, 700],
      [1440, 900],
    ] as const) {
      await page.setViewportSize({ width, height });
      const barred = width >= 600 && height >= 480;
      const name = page.getByRole('heading', { name: 'Watch TV' }).getByRole('button');
      await expect(name).toHaveCount(barred ? 0 : 1);
      const [shown, off] = barred
        ? [
            banner(page).getByRole('button', { name: 'Watch TV' }),
            banner(page).getByRole('button', { name: 'Power Off' }),
          ]
        : [name, page.getByRole('button', { name: 'Turn off' })];
      await expect(shown).toBeVisible();
      await expect(off).toBeEnabled();
    }
  });

test('has the saved buttons in the grid on a phone, numbers and every command in More keys', async ({
  page,
}) => {
  await page.setViewportSize({ width: 360, height: 780 });
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');

  // The button of the deleted projector is left out.
  await expect(
    keypad(page).getByRole('region', { name: 'On-screen buttons' }).getByRole('button'),
  ).toHaveText(['TV input']);
  await keypad(page).getByRole('button', { name: 'More keys' }).click();
  const sheet = page.getByRole('dialog', { name: 'More keys' });

  await sheet
    .getByRole('region', { name: 'Number pad' })
    .getByRole('button', { name: '5' })
    .click();
  await expect
    .poll(() => irSends(hub).at(-1))
    .toEqual({
      deviceId: '2001',
      command: 'Number5',
      live: true,
    });

  await sheet.getByRole('button', { name: 'All device commands' }).click();
  await sheet.getByRole('searchbox', { name: 'Search commands' }).fill('hdmi');
  await sheet.getByRole('button', { name: /^InputHdmi1/ }).click();
  await expect
    .poll(() => irSends(hub).at(-1))
    .toEqual({
      deviceId: '2002',
      command: 'InputHdmi1',
      live: true,
    });
});

test('has the grid beside the block on a wide window, under it below 840 px, and previews the key under the mouse', async ({
  page,
}) => {
  await page.setViewportSize({ width: 840, height: 900 });
  await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');

  const mute = keypad(page).getByRole('button', { name: 'Mute' });
  const playback = keypad(page).getByRole('region', { name: 'Playback' });
  await expect(playback).toBeVisible();
  const ok = keypad(page).getByRole('button', { name: 'OK', exact: true });
  const boxes = () => Promise.all([ok, playback].map(async (it) => (await it.boundingBox())!));
  const [block, grid] = await boxes();
  expect(grid!.x).toBeGreaterThan(block!.x + block!.width);
  expect(grid!.y).toBeLessThan(block!.y);

  await mute.hover();
  await expect(page.getByText('Mute → Amplifier · Mute')).toBeVisible();

  const stacked = async () => {
    const [above, under] = await boxes();
    expect(under!.y).toBeGreaterThan(above!.y + above!.height);
  };
  // Large text takes the room of the second column.
  await page.evaluate(() => (document.documentElement.style.fontSize = '200%'));
  await expect(stacked).toPass();
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(840);
  await page.evaluate(() => (document.documentElement.style.fontSize = ''));
  await page.setViewportSize({ width: 839, height: 900 });
  await expect(stacked).toPass();
});

for (const [width, height] of [
  [360, 780],
  [1440, 900],
] as const)
  test(`has the volume above the arrows and three keys below at ${width}x${height}, an empty place kept`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height });
    await fakeHub(page, activityState('1001', 2));
    const show = async (below: unknown[]) => {
      const record = { block: { below }, sections: [{ keys: [{ key: 'play' }] }] };
      await page.route('**/api/ui-remote-layout', (route) =>
        route.fulfill({ json: { layouts: { web_activity_1001: record } } }),
      );
      await page.goto('/#/remote');
      await page.reload();
      await expect(keypad(page)).toBeVisible();
    };
    const box = async (name: string) =>
      (await keypad(page).getByRole('button', { name, exact: true }).boundingBox())!;

    await show([{ key: 'home' }, { key: 'back' }, { key: 'exit' }]);
    const [mute, up, down] = [await box('Mute'), await box('Up'), await box('Down')];
    expect(mute.y + mute.height).toBeLessThanOrEqual(up.y);
    for (const [below, above] of [
      ['Home', 'Volume down'],
      ['Back', 'Mute'],
      ['Exit', 'Volume up'],
    ] as const) {
      const [one, other] = [await box(below), await box(above)];
      expect(one.y).toBeGreaterThanOrEqual(down.y + down.height);
      expect([one.x, one.width]).toEqual([other.x, other.width]);
    }

    // DVR has no command here: its place is empty, and Back stays in the middle.
    await show([{ key: 'dvr' }, { key: 'back' }, null]);
    expect((await box('Back')).x).toBe((await box('Mute')).x);
    const row = keypad(page).getByRole('group', { name: 'Below the arrows' });
    await expect(row.getByRole('button')).toHaveCount(1);
    await show([{ key: 'dvr' }, null, null]);
    await expect(row).toHaveCount(0);
  });

test('shows the web remote’s own record: titles, empty slots, colours, and no hidden block', async ({
  page,
}) => {
  const hub = await fakeHub(page, activityState('1001', 2));
  await page.route('**/api/ui-remote-layout', (route) =>
    route.fulfill({
      json: {
        layouts: {
          activity_1001: { grid: [] },
          web_activity_1001: {
            block: { hidden: true },
            sections: [
              {
                title: 'My apps',
                keys: [
                  null,
                  { deviceId: '2001', command: 'Source', label: 'Apps', variant: 'danger' },
                ],
              },
              { preset: 'playback', keys: [{ key: 'play' }] },
            ],
          },
        },
      },
    }),
  );
  await page.goto('/#/remote');

  const apps = keypad(page).getByRole('region', { name: 'My apps' });
  const playback = keypad(page).getByRole('region', { name: 'Playback' });
  await expect(apps.getByRole('button')).toHaveText(['Apps']);
  await expect(playback.getByRole('button')).toHaveCount(1);
  await expect(keypad(page).getByRole('button', { name: 'Volume up' })).toHaveCount(0);
  const [app, play] = [
    (await apps.getByRole('button').boundingBox())!,
    (await playback.getByRole('button').boundingBox())!,
  ];
  // The empty slot before it stays empty.
  expect(app.x).toBeGreaterThan(play.x + play.width);

  await apps.getByRole('button').click();
  await expect
    .poll(() => irSends(hub).at(-1))
    .toEqual({ deviceId: '2001', command: 'Source', live: true });
});

test('draws the colour of a saved on-screen button, at rest and under the mouse', async ({
  page,
}) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  await fakeHub(page, activityState('1001', 2));
  await page.route('**/api/ui-remote-layout', (route) =>
    route.fulfill({
      json: {
        layouts: {
          activity_1001: {
            grid: [
              { deviceId: '2001', command: 'Source', label: 'Plain' },
              { deviceId: '2001', command: 'PowerToggle', label: 'Red', variant: 'danger' },
            ],
          },
        },
      },
    }),
  );
  await page.goto('/#/remote');
  const buttons = page.getByRole('region', { name: 'On-screen buttons' });
  const face = (name: string) =>
    buttons.getByRole('button', { name }).evaluate((key) => getComputedStyle(key).backgroundColor);

  await expect(buttons.getByRole('button')).toHaveText(['Plain', 'Red']);
  const [plain, red] = [await face('Plain'), await face('Red')];
  expect(red).not.toBe(plain);
  await buttons.getByRole('button', { name: 'Red' }).hover();
  await expect.poll(() => face('Red')).not.toBe(red);
});

test('the activity tiles keep an outline in forced colours, where fills are dropped', async ({
  page,
}) => {
  await fakeHub(page);
  await page.emulateMedia({ forcedColors: 'active' });
  await page.goto('/#/remote');
  const tile = cards(page).getByRole('button', { name: /Watch TV/ });
  await expect(tile).toHaveCSS('border-top-style', 'solid');
  await expect(tile).toHaveCSS('border-top-width', '1px');
});

test('keeps four slots a row on a phone, at 200 % text too, and Tab in reading order', async ({
  page,
}) => {
  await page.setViewportSize({ width: 360, height: 800 });
  await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  const playback = keypad(page).getByRole('region', { name: 'Playback' }).getByRole('button');
  await expect(playback).toHaveCount(4);

  for (const size of ['100%', '200%']) {
    await page.evaluate((value) => (document.documentElement.style.fontSize = value), size);
    const tops = await playback.evaluateAll((keys) =>
      keys.map((key) => key.getBoundingClientRect().top),
    );
    expect(new Set(tops).size).toBe(1);
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(360);
  }

  // The volume, the arrows and the keys below them, then the grid.
  await keypad(page).getByRole('button', { name: 'Volume down' }).focus();
  const block = ['Mute', 'Volume up', 'Up', 'Left', 'OK', 'Right', 'Down', 'Home', 'Back', 'Exit'];
  for (const name of block) {
    await page.keyboard.press('Tab');
    await expect(keypad(page).getByRole('button', { name, exact: true })).toBeFocused();
  }
  await page.keyboard.press('Tab');
  await expect(playback.first()).toBeFocused();
});
