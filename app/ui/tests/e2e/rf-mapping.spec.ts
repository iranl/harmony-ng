import { expect, test, type Page } from '@playwright/test';
import { companion, elite, empty, fakeHub, rfStatus } from './support/rf-hub.ts';

/** The button map of a Harmony RF slot (docs/UI_INVENTORY.md 11.3), against a Hub with sign-in off. */
const ampMute = { type: 'command', action: 'device_cmd', deviceId: '2', command: 'Mute' };
const withCompanion = rfStatus({
  slots: [elite, companion, empty(3), empty(4), empty(5), empty(6)],
});

const key = (page: Page, name: string) =>
  page.getByRole('button', { name: new RegExp(`^${name}:`) });

test('binds a key, keeps it through a live event, saves it and reverts the next one', async ({
  page,
}) => {
  const hub = await fakeHub(page, {
    maps: { '1': { activities: { '-1': { VolumeMute: ampMute } } } },
  });
  await page.goto('/#/settings/remotes/1/buttons');

  await page.getByLabel('Activity', { exact: true }).selectOption('Watch TV');
  await expect(key(page, 'Mute')).toHaveAccessibleName('Mute: Amplifier › Mute (Inherited)');

  await key(page, 'Guide').click();
  const editor = page.getByRole('dialog', { name: /Guide/ });
  await editor.getByLabel('Action type').selectOption('command');
  await editor.getByLabel('Target device').selectOption('Living Room TV');
  await editor.getByRole('combobox', { name: 'Command' }).selectOption('Guide');
  await editor.getByRole('button', { name: 'Save' }).click();

  // A live event does not touch the unsaved map.
  hub.push(rfStatus({ sync_pending: true, sync_pending_slot: 1 }));
  await expect(
    page.getByText('Remote settings changed for slot 1', { exact: false }),
  ).toBeVisible();
  await expect(key(page, 'Guide')).toHaveAccessibleName('Guide: Living Room TV › Guide (Set here)');
  // The banner pushes what the Hub stored; the screen's own Push waits for the save.
  await expect(page.getByRole('button', { name: 'Push to remote' }).last()).toBeDisabled();

  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(page.getByText('Remote map saved to Hub.')).toBeVisible();
  expect(hub.posts).toEqual([
    {
      path: '/api/rf-mapping-save?slot=1',
      body: {
        activities: {
          '-1': { VolumeMute: ampMute },
          '100': {
            Guide: { type: 'command', action: 'device_cmd', deviceId: '1', command: 'Guide' },
          },
        },
        devices: {},
        layers: {},
      },
    },
  ]);

  // The next change goes back exactly to what the Hub stored.
  await key(page, 'Mute').click();
  await page.getByRole('dialog').getByLabel('Action type').selectOption('activity_stop');
  await page.getByRole('dialog').getByRole('button', { name: 'Save' }).click();
  await expect(key(page, 'Mute')).toHaveAccessibleName(/\(Set here\)$/);
  await page.getByRole('button', { name: 'Revert' }).click();
  await expect(key(page, 'Mute')).toHaveAccessibleName('Mute: Amplifier › Mute (Inherited)');
  await expect(page.getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
  await page.getByRole('button', { name: 'Push to remote' }).last().click();
  await expect(page.getByText('Push to remote requested.')).toBeVisible();
});

test('adds, edits and orders the on-screen buttons of an activity and of a device page', async ({
  page,
}) => {
  const hub = await fakeHub(page, {
    maps: { '1': { activities: { '-1': { VolumeMute: ampMute } } } },
  });
  await page.goto('/#/settings/remotes/1/buttons');
  await page.getByLabel('Activity', { exact: true }).selectOption('Watch TV');

  for (const command of ['Guide', 'Mute']) {
    await page.getByRole('button', { name: 'Add a button' }).click();
    const sheet = page.getByRole('dialog', { name: 'New on-screen button' });
    await sheet.getByRole('combobox', { name: 'Command' }).selectOption(command);
    await sheet.getByRole('button', { name: 'Save' }).click();
  }
  await page.getByRole('button', { name: 'More for Mute' }).click();
  await page.getByRole('menuitem', { name: 'Move up' }).click();
  await page
    .getByRole('list', { name: 'On-screen buttons' })
    .getByRole('button', { name: /^Guide/ })
    .click();
  await page.getByRole('dialog').getByLabel('Width').selectOption('Half width');
  await page.getByRole('dialog').getByRole('button', { name: 'Save' }).click();

  // The amplifier's page: its own buttons, starting from its commands.
  await page.getByRole('tab', { name: 'Device' }).click();
  await page.getByLabel('Device', { exact: true }).selectOption('Amplifier');
  await page.getByRole('button', { name: 'Choose the buttons' }).click();
  await page.getByRole('button', { name: 'More for VolumeUp' }).click();
  await page.getByRole('menuitem', { name: 'Remove' }).click();

  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(page.getByText('Remote map saved to Hub.')).toBeVisible();
  const body = hub.posts[0]!.body as {
    activities: Record<string, { screen_buttons?: unknown }>;
    devices: Record<string, { screen_buttons?: unknown }>;
  };
  expect(body.activities['100']!.screen_buttons).toEqual([
    { label: 'Mute', deviceId: '1', command: 'Mute' },
    { label: 'Guide', deviceId: '1', command: 'Guide', width: '50' },
  ]);
  expect(body.devices['2']!.screen_buttons).toEqual(
    expect.not.arrayContaining([expect.objectContaining({ command: 'VolumeUp' })]),
  );
});

test('copies a slot, then previews a preset before it binds the activity only', async ({
  page,
}) => {
  const companionMap = { activities: { '-1': { VolumeMute: ampMute } }, devices: {} };
  const hub = await fakeHub(page, { maps: { '2': companionMap }, status: withCompanion });
  await page.goto('/#/settings/remotes/2/buttons');

  // The Companion: its number keys on the picture, no device pages, no push.
  await expect(key(page, 'Number 5')).toBeVisible();
  await expect(page.getByRole('tab', { name: 'Device' })).toBeDisabled();
  await expect(page.getByRole('button', { name: 'Push to remote' })).toHaveCount(0);

  await page.getByRole('tab', { name: 'Elite' }).click();
  await expect(page).toHaveURL(/#\/settings\/remotes\/1\/buttons$/);
  await page.getByRole('button', { name: 'Copy from a slot' }).click();
  const copy = page.getByRole('dialog', { name: 'Copy to slot 1' });
  await copy.getByLabel('Copy from').selectOption('2');
  await copy.getByRole('button', { name: 'Copy', exact: true }).click();
  await expect(page.getByText('Slot 2 copied to slot 1.')).toBeVisible();
  await expect(key(page, 'Mute')).toHaveAccessibleName('Mute: Amplifier › Mute (Set here)');

  await page.getByLabel('Activity', { exact: true }).selectOption('Watch TV');
  await page.getByRole('button', { name: 'Navigation and volume from a device' }).click();
  const preset = page.getByRole('dialog');
  await preset.getByLabel('Device').selectOption('Amplifier');
  await expect(preset.getByRole('listitem')).toHaveText([
    'Up → DirectionUp',
    'Down → DirectionDown',
    'OK → Select',
    'Volume up → VolumeUp',
    'Volume down → VolumeDown',
    'Mute → Mute',
  ]);
  await preset.getByRole('button', { name: 'Bind 6 keys' }).click();
  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(page.getByText('Remote map saved to Hub.')).toBeVisible();

  const saved = hub.posts.at(-1)!;
  expect(saved.path).toBe('/api/rf-mapping-save?slot=1');
  // Off / Idle and the device pages are as the copy left them; slot 2 is not touched.
  expect(saved.body).toMatchObject({ activities: { '-1': { VolumeMute: ampMute } }, devices: {} });
  expect(Object.keys((saved.body as { activities: object }).activities).sort()).toEqual([
    '-1',
    '100',
  ]);
  expect(hub.maps['2']).toEqual(companionMap);
});

test('goes from one remote to the next in the same activity, asking about unsaved changes', async ({
  page,
}) => {
  const hub = await fakeHub(page, { status: withCompanion });
  await page.goto('/#/settings/remotes');
  await expect(page.getByRole('list', { name: 'Slot 1' })).toBeVisible();
  await page.goto('/#/settings/remotes/1/buttons/100');
  const activity = page.getByLabel('Activity', { exact: true });
  const tab = (name: string) => page.getByRole('tab', { name, exact: true });
  await expect(activity).toHaveValue('100');

  await tab('Companion').click();
  await expect(page).toHaveURL(/#\/settings\/remotes\/2\/buttons\/100$/);
  await expect(key(page, 'Number 5')).toBeVisible();
  await expect(activity).toHaveValue('100');
  await tab('Elite').click();
  await expect(key(page, 'Guide')).toBeVisible();

  // The keys and the settings are one page, with one save.
  await key(page, 'Guide').click();
  const editor = page.getByRole('dialog', { name: /Guide/ });
  await editor.getByLabel('Action type').selectOption('activity_stop');
  await editor.getByRole('button', { name: 'Save' }).click();
  await page.getByRole('button', { name: 'Brighter' }).click();

  await tab('Companion').click();
  const leave = page.getByRole('alertdialog');
  await leave.getByRole('button', { name: 'Keep editing' }).click();
  await expect(tab('Elite')).toHaveAttribute('aria-selected', 'true');
  await expect(key(page, 'Guide')).toHaveAccessibleName(/\(Set here\)$/);
  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(page.getByText(/^Saved\. A remote that is asleep/)).toBeVisible();
  expect(hub.posts.map(({ path }) => path)).toEqual([
    '/api/rf-mapping-save?slot=1',
    '/api/rf/remote-config?slot=1',
  ]);

  // Back leaves the remotes, whatever tabs were opened.
  await tab('Companion').click();
  await expect(key(page, 'Number 5')).toBeVisible();
  await page.goBack();
  await expect(page).toHaveURL(/#\/settings\/remotes$/);
});

test('loads the screen renderer only when the preview opens, and once', async ({ page }) => {
  const hub = await fakeHub(page, { preview: true });
  await page.goto('/#/settings/remotes/1/buttons');
  await expect(key(page, 'OK')).toBeVisible();
  expect(hub.previews).toEqual([]);

  await page.getByRole('button', { name: 'Show the screen' }).click();
  const screen = page.getByRole('img', { name: /The remote's screen/ });
  await expect(screen).toBeVisible();
  expect(hub.previews).toHaveLength(1);
  expect(hub.previews[0]).toMatch(/\/assets\/remote_preview\.js\?v=\w+$/);
  expect(
    await page.evaluate(() => (window as { previewState?: { view: string } }).previewState?.view),
  ).toBe('activities');

  await page.getByRole('tab', { name: 'Devices' }).click();
  await expect
    .poll(() =>
      page.evaluate(() => (window as { previewState?: { view: string } }).previewState?.view),
    )
    .toBe('devices');

  // Back on the page later: the loaded renderer is used again, not fetched.
  await page.getByRole('button', { name: 'Back', exact: true }).click();
  await page.goto('/#/settings/remotes/1/buttons');
  await page.getByRole('button', { name: 'Show the screen' }).click();
  await expect(page.getByRole('img', { name: /The remote's screen/ })).toBeVisible();
  expect(hub.previews).toHaveLength(1);
});

test("keeps a Smart Keyboard's keys 48 px on a phone, its typing keys scrolling sideways", async ({
  page,
}) => {
  const keyboard = { ...companion, model: 'smart_keyboard' };
  await page.setViewportSize({ width: 360, height: 780 });
  await fakeHub(page, {
    status: rfStatus({ slots: [elite, keyboard, empty(3), empty(4), empty(5), empty(6)] }),
  });
  await page.goto('/#/settings/remotes/2/buttons');
  const remote = page.getByRole('group', { name: 'Remote keys' });
  const typing = page.getByRole('group', { name: 'Keyboard' });
  const frame = page.locator('section', { has: typing }).locator('.frame');
  await expect(typing).toBeVisible();

  for (const picture of [remote, typing]) {
    const sides = await picture
      .locator('[data-key]')
      .evaluateAll((keys) =>
        keys.map((one) =>
          Math.min(one.getBoundingClientRect().width, one.getBoundingClientRect().height),
        ),
      );
    expect(Math.min(...sides)).toBeGreaterThanOrEqual(47.9);
  }

  // The keys past the edge fade out, and the page itself does not scroll sideways.
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(360);
  await expect(frame).toHaveCSS('mask-image', /linear-gradient/);
  const inFrame = async (name: string) => {
    const [box, one] = await Promise.all([frame.boundingBox(), key(page, name).boundingBox()]);
    return one!.x >= box!.x && one!.x + one!.width <= box!.x + box!.width;
  };

  // A tap on a key cut by the edge brings it whole into the frame.
  expect(await inFrame('Function key 5')).toBe(false);
  await key(page, 'Function key 5').dispatchEvent('click');
  await page
    .getByRole('dialog', { name: /Function key 5/ })
    .getByRole('button', { name: 'Cancel' })
    .click();
  expect(await inFrame('Function key 5')).toBe(true);

  // A key reached with the keyboard scrolls in and opens as well.
  await key(page, 'Delete').focus();
  await page.keyboard.press('Enter');
  await page
    .getByRole('dialog', { name: /Delete/ })
    .getByRole('button', { name: 'Cancel' })
    .click();
  expect(await inFrame('Delete')).toBe(true);

  // On a wide screen the whole keyboard fits.
  await page.setViewportSize({ width: 1440, height: 1000 });
  await expect(frame).toHaveCSS('mask-image', 'none');
  expect(await frame.evaluate((element) => element.scrollWidth - element.clientWidth)).toBe(0);
});

test('lights a key bound here while it is down on the remote, with a readable legend', async ({
  page,
}) => {
  const hub = await fakeHub(page, {
    maps: {
      '1': { activities: { '-1': { VolumeMute: { ...ampMute, longPress: ampMute } } } },
    },
  });
  await page.goto('/#/settings/remotes/1/buttons');
  const mute = key(page, 'Mute');
  await expect(mute).toHaveAccessibleName(/\(Set here\)$/);
  const colour = (value: string) =>
    page.evaluate((name) => {
      const probe = document.body.appendChild(document.createElement('i'));
      probe.style.color = name;
      const computed = getComputedStyle(probe).color;
      probe.remove();
      return computed;
    }, value);
  const body = mute.locator('> :first-child');
  await expect(body).toHaveCSS('fill', await colour('var(--primary-container)'));

  hub.push({
    type: 'button',
    slot: 1,
    button: 'VolumeMute',
    action: 'press',
    source: 'remote_rf',
  });
  await expect(body).toHaveCSS('fill', await colour('var(--primary)'));
  const onPrimary = await colour('var(--on-primary)');
  await expect(mute.locator('.glyph')).toHaveCSS('fill', onPrimary);
  await expect(mute.locator('.multi')).toHaveCSS('fill', onPrimary);
  await expect(mute.locator('.glyph .line').first()).toHaveCSS('stroke', onPrimary);

  // Dark, where the system's highlighted text and the app's own differ.
  await page.emulateMedia({ forcedColors: 'active', colorScheme: 'dark' });
  // Chromium changes the system colours a few milliseconds after the media query: each try reads them again.
  await expect(async () => {
    const once = { timeout: 250 };
    await expect(body).toHaveCSS('fill', await colour('Highlight'), once);
    const highlightText = await colour('HighlightText');
    await expect(mute.locator('.multi')).toHaveCSS('fill', highlightText, once);
    await expect(mute.locator('.glyph')).toHaveCSS('fill', highlightText, once);
    await expect(mute.locator('.glyph .line').first()).toHaveCSS('stroke', highlightText, once);
  }).toPass({ timeout: 5000 });
});
