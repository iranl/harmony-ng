import { expect, test } from '@playwright/test';
import { ota, remoteConfig, rfStatus, fakeHub } from './support/rf-hub.ts';
import { expectSnackbarAbove, scrollToEnd } from './support/snackbar.ts';

/** Settings, Remotes against a Hub with sign-in off (docs/API.md 7). */
test('pairs, updates and unpairs the remotes of the Hub', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings');

  await page.getByRole('link', { name: /Remotes.*Harmony Elite · 73% · in sync/ }).click();
  const slot1 = page.getByRole('list', { name: 'Slot 1' });
  await expect(slot1.getByText('Battery')).toBeVisible();
  await expect(slot1.getByText('73% · 4.03 V · charging')).toBeVisible();
  // The Hub runs a development build and the remote reports its first three fields.
  await expect(slot1.getByText(/RF carries three version fields/)).toBeVisible();

  // Pairing into slot 3, then closing the window.
  await page.getByRole('button', { name: 'Pair a remote to slot 3' }).click();
  hub.push(rfStatus({ pairing_active: true }));
  await expect(page.getByText('Open for 30 seconds: the next remote joins slot 3')).toBeVisible();
  await page.getByRole('button', { name: 'Cancel pairing' }).click();
  hub.push(rfStatus());
  await expect(page.getByText('Closed')).toBeVisible();

  // The update: confirmed, followed on the card and in the banner over every screen.
  await slot1.getByRole('button', { name: 'Update' }).click();
  await page.getByRole('button', { name: 'Start the update' }).click();
  const sending = (sent: number) =>
    rfStatus({
      ota: { ...ota, in_progress: true, slot: 1, status: 1, sent_chunks: sent, total_chunks: 100 },
    });
  hub.push(sending(40));
  await expect(slot1.getByText(/Sending the update: 40%/)).toBeVisible();
  await expect(
    page.getByText('Updating the remote in slot 1: 40%. Keep it near the Hub.'),
  ).toBeVisible();
  await expect(page.getByRole('button', { name: 'Unpair all' })).toBeDisabled();
  await page.getByRole('button', { name: 'Back' }).click();
  hub.push(sending(80));
  await expect(
    page.getByText('Updating the remote in slot 1: 80%. Keep it near the Hub.'),
  ).toBeVisible();
  hub.push(rfStatus({ ota: { ...ota, slot: 1, status: 2 } }));
  await expect(page.getByText(/Updating the remote in slot 1/)).toHaveCount(0);

  // Unpair all asks first.
  await page.getByRole('link', { name: /Remotes/ }).click();
  await page.getByRole('button', { name: 'Unpair all' }).click();
  await page.getByRole('alertdialog').getByRole('button', { name: 'Unpair all' }).click();

  expect(hub.posts.map((post) => post.path)).toEqual([
    '/api/rf/pair?slot=3',
    '/api/rf/stop-pair',
    '/api/rf/ota-start?slot=1',
    '/api/rf/unpair?slot=0',
  ]);
});

test('saves the settings of a remote, headless only after two confirmations', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/1');

  await page.getByRole('button', { name: /Theme/ }).click();
  // The sheet closes on the pick.
  await page.getByRole('radio', { name: 'Dark' }).click();
  await page.getByRole('switch', { name: /Headless/ }).click();
  await page.getByRole('button', { name: 'Continue' }).click();
  await page.getByRole('button', { name: 'Turn the screen off' }).click();
  await expect(page.getByRole('switch', { name: /Headless/ })).toHaveAttribute(
    'aria-checked',
    'true',
  );
  await page.getByRole('button', { name: 'Save and send' }).click();

  await expect(
    page.getByText('Saved. A remote that is asleep gets the settings when it wakes.'),
  ).toBeVisible();
  // The page shows what the Hub stored, read again after the save.
  await expect(page.getByRole('button', { name: /Theme/ })).toContainText('Dark');
  await expect(page.getByRole('button', { name: 'Save and send' })).toBeDisabled();
  expect(hub.posts).toEqual([
    {
      path: '/api/rf/remote-config?slot=1',
      // Every setting goes back: the Hub replaces the whole file.
      body: expect.objectContaining({
        ...remoteConfig,
        theme: 'dark',
        noScreen: true,
        no_screen: 1,
      }),
    },
  ]);
});

test('pushes pending remote settings from the banner', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/remote');

  hub.push(
    rfStatus({
      sync_pending: true,
      sync_pending_slot: 1,
      sync_pending_diff: 'Theme: classic -> dark\nLanguage: en -> fr',
    }),
  );
  await expect(
    page.getByText('Remote settings changed for slot 1: push them to the remote.'),
  ).toBeVisible();
  await page.getByText('Pending changes').click();
  // One change per line, as the Hub wrote them.
  const diff = page.getByText(/^Theme: classic -> dark/);
  await expect(diff).toBeVisible();
  expect(await diff.innerText()).toBe('Theme: classic -> dark\nLanguage: en -> fr');
  await page.getByRole('button', { name: 'Push to remote' }).click();

  await expect(page.getByText('Settings sent to the remotes.')).toBeVisible();
  expect(hub.posts.map((post) => post.path)).toEqual(['/api/rf/push-config']);
});

test('keeps Push from a remote page with unsaved changes until they are saved', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  hub.push(rfStatus({ sync_pending: true, sync_pending_slot: 1 }));
  const push = page.getByRole('button', { name: 'Push to remote' });
  const hint = page.getByText('Save the changes on this page first.');
  await expect(push).toBeVisible();

  await page.getByRole('button', { name: /Theme/ }).click();
  await page.getByRole('radio', { name: 'Dark' }).click();
  await expect(push).toBeHidden();
  await expect(hint).toBeVisible();

  await page.getByRole('button', { name: 'Save and send' }).click();
  await expect(push).toBeVisible();
  await expect(hint).toBeHidden();
});

test('keeps the snackbar above the Save bar of a remote, at the end of the page', async ({
  page,
}) => {
  await page.setViewportSize({ width: 390, height: 700 });
  await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  await page.getByRole('button', { name: /Theme/ }).click();
  await page.getByRole('radio', { name: 'Dark' }).click();
  await page.getByRole('button', { name: 'Save and send' }).click();
  await scrollToEnd(page);

  await expectSnackbarAbove(
    page,
    'Saved. A remote that is asleep gets the settings when it wakes.',
  );
});

test('keeps the Save bar of a remote above the bottom navigation of a medium window', async ({
  page,
}) => {
  await page.setViewportSize({ width: 700, height: 520 });
  await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  const save = page.getByRole('button', { name: 'Save and send' });
  await expect(save).toBeVisible();

  const { y, height } = (await save.boundingBox())!;
  const navigation = (await page.getByRole('navigation', { name: 'Primary' }).boundingBox())!;
  expect(y + height).toBeLessThanOrEqual(navigation.y);
});
