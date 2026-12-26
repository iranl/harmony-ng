import { expect, test, type Page } from '@playwright/test';
import { companion, elite, empty, fakeHub, rfStatus } from './support/rf-hub.ts';

/** Copying keys between the web remote and a physical one (docs/BUTTON_EDITING_DESIGN.md 4.5). */
const bind = (deviceId: string, command: string) => ({
  type: 'command',
  action: 'device_cmd',
  deviceId,
  command,
});
const layer = { type: 'layer_toggle', action: 'layer_toggle', layer: 'kodi' };

/** Mute and a section are the user's; Exit is on no key of the web remote. */
const webRecord = {
  block: {
    keys: { mute: { deviceId: '1', command: 'Mute' } },
    below: [null, { key: 'back', deviceId: '1', command: 'Guide' }, null],
  },
  sections: [{ title: 'Mine', keys: [{ deviceId: '1', command: 'PowerToggle', label: 'TV' }] }],
};
const eliteMap = {
  activities: {
    '-1': { VolumeMute: bind('2', 'Mute') },
    '100': { VolumeUp: layer, VolumeDown: bind('2', 'VolumeDown'), Exit: bind('1', 'Guide') },
  },
  devices: {},
  layers: { kodi: {} },
};

const openHub = (page: Page) =>
  fakeHub(page, {
    maps: { '1': structuredClone(eliteMap) },
    layouts: { web_activity_100: structuredClone(webRecord) },
    status: rfStatus({ slots: [elite, companion, empty(3), empty(4), empty(5), empty(6)] }),
  });
const mapKey = (page: Page, name: string) =>
  page.getByRole('button', { name: new RegExp(`^${name}:`) });
const place = (page: Page, id: string) => page.locator(`[data-place="${id}"]`);

test('copies the web remote to a physical one with a mouse, and saves only when asked', async ({
  page,
}) => {
  const hub = await openHub(page);
  await page.goto('/#/settings/remotes/1/buttons/100');
  await page.getByRole('button', { name: 'Copy from', exact: true }).click();
  const sheet = page.getByRole('dialog', { name: 'Copy to slot 1' });
  await sheet.getByLabel('Copy from').selectOption('Web remote · Watch TV');
  await expect(sheet.getByRole('listitem')).toHaveText([
    '5 keys will change: Mute, Up, Down, OK, Back',
    '1 key already sends the same: Volume down',
    /^Skipped, no device command on the source: Left, Right, Exit, Menu, /,
    'Skipped, used for something else on this remote: Volume up',
  ]);
  await sheet.getByRole('button', { name: 'Copy', exact: true }).click();

  await expect(page.getByText('5 keys copied. Save to keep them.')).toBeVisible();
  await expect(mapKey(page, 'Mute')).toHaveAccessibleName(/Living Room TV › Mute \(Set here\)/);
  await expect(mapKey(page, 'Exit')).toHaveAccessibleName(/Living Room TV › Guide \(Set here\)/);
  expect(hub.posts).toEqual([]);

  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(page.getByText('Remote map saved to Hub.')).toBeVisible();
  // One save, and no push to the remote.
  expect(hub.posts).toEqual([
    {
      path: '/api/rf-mapping-save?slot=1',
      body: {
        ...eliteMap,
        activities: {
          ...eliteMap.activities,
          '100': {
            ...eliteMap.activities['100'],
            VolumeMute: bind('1', 'Mute'),
            DirectionUp: bind('2', 'DirectionUp'),
            DirectionDown: bind('2', 'DirectionDown'),
            Select: bind('2', 'Select'),
            Back: bind('1', 'Guide'),
          },
        },
      },
    },
  ]);
});

test.describe('by touch, on a phone', () => {
  test.use({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true });

  test('copies a physical remote to the web remote, undoes it, and saves it', async ({ page }) => {
    const hub = await openHub(page);
    await page.goto('/#/remote/edit/100');
    await page.getByRole('button', { name: 'Copy from', exact: true }).tap();
    const sheet = page.getByRole('dialog', { name: 'Copy to the web remote' });
    // The Companion has no map: only the Elite is offered.
    await expect(sheet.getByRole('option')).toHaveText(['Slot 1 · Harmony Elite']);
    await expect(sheet.getByRole('listitem')).toHaveText([
      '1 key will change: Mute',
      '1 key already sends the same: Volume down',
      /^Skipped, no device command on the source: Volume up, Up, /,
      'Skipped, not shown on the web remote: Exit',
    ]);
    await sheet.getByRole('button', { name: 'Copy', exact: true }).tap();
    await expect(sheet).toHaveCount(0);
    await expect(place(page, 'key-mute')).toHaveAccessibleName('Mute, Amplifier, Mute');
    await expect(place(page, 'slot-0-0')).toHaveAccessibleName('TV, Living Room TV, PowerToggle');

    await page.getByRole('button', { name: 'Undo' }).tap();
    await expect(place(page, 'key-mute')).toHaveAccessibleName('Mute, Living Room TV, Mute');
    await page.getByRole('button', { name: 'Redo' }).tap();
    expect(hub.posts).toEqual([]);
    await page.getByRole('button', { name: 'Save', exact: true }).tap();
    await expect.poll(() => hub.posts.length).toBe(1);
    expect(hub.posts[0]).toEqual({
      path: '/api/ui-remote-layout',
      body: {
        layouts: {
          web_activity_100: {
            ...webRecord,
            block: { ...webRecord.block, keys: { mute: { deviceId: '2', command: 'Mute' } } },
          },
        },
      },
    });
  });
});

test('copies in both directions with the keyboard alone', async ({ page }) => {
  const hub = await openHub(page);
  await page.goto('/#/remote/edit/100');
  const copy = page.getByRole('button', { name: 'Copy from', exact: true });
  const submit = page.getByRole('dialog').getByRole('button', { name: 'Copy', exact: true });
  await copy.focus();
  await page.keyboard.press('Enter');
  await expect(page.getByRole('dialog').getByLabel('Copy from')).toBeFocused();
  await page.keyboard.press('Escape');
  await expect(page.getByRole('dialog')).toHaveCount(0);
  await expect(copy).toBeFocused();

  await page.keyboard.press('Enter');
  // The remotes' maps are read as the sheet opens.
  await expect(page.getByRole('dialog').getByText(/will change/)).toBeVisible();
  await page.keyboard.press('Tab');
  await expect(submit).toBeFocused();
  await page.keyboard.press('Enter');
  await expect(place(page, 'key-mute')).toHaveAccessibleName('Mute, Amplifier, Mute');
  await expect(copy).toBeFocused();
  await page.keyboard.press('ControlOrMeta+z');
  await expect(place(page, 'key-mute')).toHaveAccessibleName('Mute, Living Room TV, Mute');

  await page.goto('/#/settings/remotes/2/buttons/100');
  await expect(mapKey(page, 'Mute')).toBeVisible();
  // The Companion's map is empty: the page offers the copy over it.
  await copy.focus();
  await page.keyboard.press('Enter');
  const source = page.getByRole('dialog').getByLabel('Copy from');
  await expect(source).toBeFocused();
  // A native select: its first letter picks the option.
  await page.keyboard.type('Web');
  await expect(source).toHaveValue('web');
  // The web remote is read as the sheet opens.
  await expect(page.getByRole('dialog').getByText(/keys will change/)).toBeVisible();
  await page.keyboard.press('Tab');
  await expect(submit).toBeFocused();
  await page.keyboard.press('Enter');
  await expect(mapKey(page, 'Mute')).toHaveAccessibleName(/Living Room TV › Mute \(Set here\)/);
  expect(hub.posts).toEqual([]);
});
