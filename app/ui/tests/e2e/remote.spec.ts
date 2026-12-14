import { expect, test, type Page } from '@playwright/test';
import { activityState, completed, fakeHub, step } from './fake-hub.ts';

const banner = (page: Page) => page.getByRole('region', { name: 'Activities' });
const cards = (page: Page) => page.getByRole('list', { name: 'Activities' });

test('starts an activity from a card, shows its steps and the next request, then cancels', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  await page.goto('/#/remote');

  await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
  await expect(cards(page).getByRole('button', { name: /Watch TV/ })).toContainText(
    'Living Room TV',
  );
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
  await expect(page.getByText('Next: Listen to Music')).toBeVisible();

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

  await page.getByRole('button', { name: 'Stop' }).click();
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
  await expect(banner(page).getByRole('button', { name: 'Watch TV' })).toHaveAttribute(
    'aria-pressed',
    'true',
  );
  // Away from the Remote tab, the banner carries the transition.
  hub.send(activityState('1001', 1), step('1002', 1, 2, 'Amplifier PowerOn'));
  await expect(banner(page).getByText('Starting Listen to Music…')).toBeVisible();
  await expect(banner(page).getByText('Step 1 of 2 · Amplifier PowerOn')).toBeVisible();
  hub.send(activityState('1001', 2), completed('1002'));

  await page.goBack();
  await expect(page.getByRole('heading', { name: 'Watch TV' })).toBeVisible();
  expect(hub.reads()).toBe(1);
});
