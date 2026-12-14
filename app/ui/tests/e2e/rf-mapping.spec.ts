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

  await page.getByLabel('Activity').selectOption('Watch TV');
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
  await page.getByRole('dialog').getByLabel('Action type').selectOption('command');
  await page.getByRole('dialog').getByRole('button', { name: 'Save' }).click();
  await expect(key(page, 'Mute')).toHaveAccessibleName(/\(Set here\)$/);
  await page.getByRole('button', { name: 'Revert' }).click();
  await expect(key(page, 'Mute')).toHaveAccessibleName('Mute: Amplifier › Mute (Inherited)');
  await expect(page.getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
  await page.getByRole('button', { name: 'Push to remote' }).last().click();
  await expect(page.getByText('Push to remote requested.')).toBeVisible();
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

  await page.getByLabel('Remote slot').selectOption('1');
  await expect(page).toHaveURL(/#\/settings\/remotes\/1\/buttons$/);
  await page.getByRole('button', { name: 'Copy from a slot' }).click();
  const copy = page.getByRole('dialog', { name: 'Copy to slot 1' });
  await copy.getByLabel('Copy from').selectOption('2');
  await copy.getByRole('button', { name: 'Copy', exact: true }).click();
  await expect(page.getByText('Slot 2 copied to slot 1.')).toBeVisible();
  await expect(key(page, 'Mute')).toHaveAccessibleName('Mute: Amplifier › Mute (Set here)');

  await page.getByLabel('Activity').selectOption('Watch TV');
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
