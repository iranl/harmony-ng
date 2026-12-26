import { expect, test } from '@playwright/test';
import {
  elite,
  empty,
  fakeHub,
  ota,
  pendingChanges,
  remoteConfig,
  rfStatus,
} from './support/rf-hub.ts';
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

  // The update runs from the Updates screen, after the Hub's: the card links to it. It is
  // confirmed there, followed there, on the card and in the banner over every screen.
  await slot1.getByRole('link', { name: /Update available: 4\.0\.0/ }).click();
  await expect(page).toHaveURL(/#\/settings\/updates$/);
  const row = page.getByRole('listitem').filter({ hasText: 'Harmony Elite · slot 1' });
  await row.getByRole('button', { name: 'Update', exact: true }).click();
  await page.getByRole('button', { name: 'Start the update' }).click();
  const sending = (sent: number) =>
    rfStatus({
      ota: { ...ota, in_progress: true, slot: 1, status: 1, sent_chunks: sent, total_chunks: 100 },
    });
  hub.push(sending(40));
  await expect(row.getByText(/Sending the update: 40%/)).toBeVisible();
  await expect(
    page.getByText('Updating the remote in slot 1: 40%. Keep it near the Hub.'),
  ).toBeVisible();
  await page.getByRole('button', { name: 'Back' }).click();
  hub.push(sending(80));
  await expect(slot1.getByText(/Sending the update: 80%/)).toBeVisible();
  await expect(page.getByRole('button', { name: 'Unpair all' })).toBeDisabled();
  // The remote installs, restarts, then reports its new version: the update is done.
  hub.push(rfStatus({ ota: { ...ota, slot: 1, status: 2, sent_chunks: 97, total_chunks: 100 } }));
  await expect(slot1.getByText(/Wait about a minute/)).toBeVisible();
  hub.push(
    rfStatus({
      ota: { ...ota, slot: 1, status: 2, sent_chunks: 97, total_chunks: 100 },
      slots: [
        { ...elite, sw_version: '4.0.1', ota_available: false },
        empty(2),
        empty(3),
        empty(4),
        empty(5),
        empty(6),
      ],
    }),
  );
  await expect(slot1.getByText(/^Up to date in 4\.0\.1 · /)).toBeVisible();
  await expect(page.getByText(/Updating the remote in slot 1/)).toHaveCount(0);
  // In the app, without a reload: the Updates screen keeps the result too.
  await page.evaluate(() => (location.hash = '#/settings/updates'));
  await expect(row).toContainText(/Up to date in 4\.0\.1 · /);

  // Unpair all asks first.
  await page.evaluate(() => (location.hash = '#/settings/remotes'));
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
  await page.getByRole('button', { name: 'Save to the Hub' }).click();

  await expect(
    page.getByText('Saved. A remote that is asleep gets the settings when it wakes.'),
  ).toBeVisible();
  // The page shows what the Hub stored, read again after the save.
  await expect(page.getByRole('button', { name: /Theme/ })).toContainText('Dark');
  await expect(page.getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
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

test('lists what a push will send, on a phone too', async ({ page }) => {
  await page.setViewportSize({ width: 360, height: 740 });
  const hub = await fakeHub(page);
  await page.goto('/#/settings');
  const long = `<b>${'TV'.repeat(30)}`;
  hub.push(
    rfStatus({
      sync_pending: true,
      sync_pending_changes: [{ ...pendingChanges[0], name: long }, ...pendingChanges.slice(1)],
      sync_pending_changes_omitted: 2,
    }),
  );

  // The name is text, and wraps.
  await expect(page.getByRole('status').filter({ hasText: 'To send:' })).toHaveText(
    `To send: ${long} changed · Projector added · Movie activity added · 5 more changes`,
  );
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(360);
  await page.getByText('Pending changes').click();
  await expect(
    page.getByText('Brightness, Screen timeout, Theme, Language (Slot 1)'),
  ).toBeVisible();

  await page.getByRole('button', { name: 'Push to remote' }).click();
  hub.push(rfStatus({ sync_pending_changes: [] }));
  await expect(page.getByText('To send:')).toHaveCount(0);
});

test.describe('in French', () => {
  test.use({ locale: 'fr-FR', viewport: { width: 360, height: 740 } });

  test('leaves the changes room beside a long Push label, on a phone', async ({ page }) => {
    await fakeHub(page, {
      status: rfStatus({ sync_pending: true, sync_pending_changes: pendingChanges }),
    });
    await page.goto('/#/settings');
    const message = page.getByRole('status').filter({ hasText: 'À envoyer' });
    await expect(message).toContainText('Appareil Projector ajouté');
    await expect(page.getByRole('button', { name: 'Envoyer à la télécommande' })).toBeVisible();
    expect((await message.boundingBox())!.width).toBeGreaterThan(200);
  });
});

test('keeps Push from a remote page with unsaved changes until they are saved', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  hub.push(rfStatus({ sync_pending: true, sync_pending_slot: 1 }));
  const push = page.getByRole('button', { name: 'Push to remote' });
  const hint = page.getByText('Save the changes on this page first.');
  // The banner's and the page's own.
  await expect(push).toHaveCount(2);

  await page.getByRole('button', { name: /Theme/ }).click();
  await page.getByRole('radio', { name: 'Dark' }).click();
  await expect(push).toHaveCount(1);
  await expect(push).toBeDisabled();
  await expect(hint).toBeVisible();

  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(push).toHaveCount(2);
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
  await page.getByRole('button', { name: 'Save to the Hub' }).click();
  await scrollToEnd(page);

  await expectSnackbarAbove(
    page,
    'Saved. A remote that is asleep gets the settings when it wakes.',
  );
});

test('keeps the Save bar of a remote at the bottom of a medium window, beside the rail', async ({
  page,
}) => {
  await page.setViewportSize({ width: 700, height: 520 });
  await fakeHub(page);
  await page.goto('/#/settings/remotes/1');
  const save = page.getByRole('button', { name: 'Save to the Hub' });
  await expect(save).toBeVisible();

  const { x, y, height } = (await save.boundingBox())!;
  const navigation = (await page.getByRole('navigation', { name: 'Primary' }).boundingBox())!;
  expect(y + height).toBeLessThanOrEqual(520);
  expect(x).toBeGreaterThanOrEqual(navigation.x + navigation.width);
});
