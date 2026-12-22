import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';
import { pendingPushEvent } from './support/rf-status.ts';
import { expectSnackbarAbove, scrollToEnd } from './support/snackbar.ts';

interface Step {
  type: string;
  deviceId?: string;
  command?: string;
  delay?: number;
  hold?: number;
}

interface StoredActivity {
  id: string;
  name: string;
  icon?: string;
  order: number;
  deviceIds: string[];
  startSequence: Step[] | string;
  stopSequence: Step[] | string;
  [key: string]: unknown;
}

const devices = [
  {
    id: '1',
    name: 'Receiver',
    type: 'AV Receiver',
    commands: ['PowerOn', 'InputGame', 'InputCd', 'VolumeUp', 'VolumeDown', 'Mute'],
  },
  { id: '3', name: 'TV', type: 'Television', commands: ['PowerOn', 'InputHdmi1', 'InputHdmi2'] },
  { id: '5', name: 'Console', type: 'Game Console', commands: ['PowerToggle', 'Home'] },
];

/**
 * A Hub with sign-in off (or on, for `role`) that stores the activities it is sent and lists them
 * back (docs/API.md 4.1 to 4.7). `vite preview` has no Hub, so these routes answer as one.
 */
async function fakeHub(page: Page, role: 'admin' | 'user' | null = null) {
  const hub = {
    activities: [
      {
        id: '2',
        name: 'Music',
        icon: 'music.png',
        type: 'ListenToMusic',
        order: 1,
        deviceIds: ['1'],
        startSequence: 'IRCommand|1|InputCd|300\nDelay|0|1500',
        stopSequence: [],
      },
    ] as StoredActivity[],
    current: '-1',
    posts: [] as Array<{ path: string; body: Record<string, unknown> }>,
    socket: null as WebSocketRoute | null,
  };
  await page.routeWebSocket('**/ws', (socket) => {
    hub.socket = socket;
  });
  // One paired remote, whose button map the Buttons step writes (docs/API.md 7.1, 7.6).
  await page.route('**/api/rf/status', (route) =>
    route.fulfill({
      json: { slots: [{ slot: 1, active: true, model: 'elite', model_name: 'Harmony Elite' }] },
    }),
  );
  await page.route('**/api/rf-mapping?*', (route) => route.fulfill({ json: { activities: {} } }));
  await page.route('**/api/rf-mapping-save?*', (route) => {
    hub.posts.push({ path: 'rf-mapping-save', body: route.request().postDataJSON() });
    return route.fulfill({ json: { ok: true } });
  });
  await page.route('**/api/rf/push-config', (route) =>
    route.fulfill({ json: { status: 'push_started' } }),
  );
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/settings', (route) =>
    route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: false } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({
      json:
        role === null
          ? { ok: true, auth_enabled: false, authenticated: false }
          : { ok: true, auth_enabled: true, authenticated: true, username: 'guest', role },
    }),
  );
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/activities', (route) =>
    route.fulfill({
      json: {
        activities: [...hub.activities].sort((a, b) => a.order - b.order),
        currentId: hub.current,
        state: hub.current === '-1' ? 0 : 2,
      },
    }),
  );
  await page.route('**/api/activity-test-sequence', (route) => {
    const body = route.request().postDataJSON() as { steps: unknown[] };
    hub.posts.push({ path: 'activity-test-sequence', body });
    return route.fulfill({ json: { ok: true, executed: body.steps.length } });
  });
  for (const path of ['activity-save', 'activity-delete', 'activity-start', 'activity-stop']) {
    await page.route(`**/api/${path}`, (route) => {
      const body = route.request().postDataJSON() as Record<string, unknown>;
      hub.posts.push({ path, body });
      if (path === 'activity-save') {
        const id = (body.id as string | undefined) ?? String(10 + hub.activities.length);
        hub.activities = [
          ...hub.activities.filter((activity) => activity.id !== id),
          { ...(body as unknown as StoredActivity), id },
        ];
      } else if (path === 'activity-delete') {
        hub.activities = hub.activities.filter((activity) => activity.id !== body.id);
      } else if (path === 'activity-start') {
        hub.current = body.activity as string;
      } else {
        hub.current = '-1';
      }
      return route.fulfill({ json: { ok: true, success: true, state: 'starting' } });
    });
  }
  return hub;
}

test('creates an activity in six steps and finds it in the list', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities');

  await page.getByRole('button', { name: 'New activity' }).click();
  await expect(page.getByText('Step 1 of 6')).toBeVisible();
  await page.getByRole('textbox', { name: 'Name' }).fill('Play');
  await page.getByText('Game', { exact: true }).click();
  await page.getByRole('button', { name: 'Next: Devices and roles' }).click();

  await page.getByRole('button', { name: 'Add Console' }).click();
  await page.getByRole('button', { name: 'Add Receiver' }).click();
  await page.getByRole('button', { name: 'Next: Inputs' }).click();
  await expect(
    page.getByText('We filled these in from the devices you picked. 1 of 1 set.'),
  ).toBeVisible();
  await page.getByRole('button', { name: 'Next: Buttons' }).click();
  await expect(page.getByRole('combobox', { name: 'Volume' })).toHaveValue('1');
  await page.getByRole('button', { name: 'Next: Steps' }).click();
  await page.getByRole('button', { name: 'Add a delay' }).click();
  await page.getByRole('button', { name: 'Next: Review' }).click();
  await page.getByRole('button', { name: 'Save activity' }).click();

  await expect(page).toHaveURL(/#\/activities$/);
  await expect(page.getByRole('list', { name: 'All activities' })).toContainText('Play');
  expect(hub.posts).toEqual([
    {
      path: 'activity-save',
      body: {
        type: 'Custom',
        name: 'Play',
        icon: 'game.png',
        order: 2,
        deviceIds: ['5', '1'],
        startSequence: [
          { type: 'Command', deviceId: '1', command: 'InputGame' },
          { type: 'Delay', deviceId: '0', command: '', delay: 1000 },
        ],
        stopSequence: [],
      },
    },
    {
      path: 'rf-mapping-save',
      body: {
        // The remote's only activity: an empty "-1" keeps it from being every one's fallback.
        activities: {
          '-1': {},
          '11': {
            VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '1', command: 'VolumeUp' },
            VolumeDown: {
              type: 'command',
              action: 'device_cmd',
              deviceId: '1',
              command: 'VolumeDown',
            },
            VolumeMute: { type: 'command', action: 'device_cmd', deviceId: '1', command: 'Mute' },
          },
        },
        devices: {},
        layers: {},
      },
    },
  ]);
});

test('saves an activity of an older generation without losing a step', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities/2/edit');

  await page.getByRole('button', { name: 'Review' }).click();
  await expect(page.getByText('Steps: 2 on, 0 off')).toBeVisible();
  await page.getByRole('button', { name: 'Save activity' }).click();

  await expect(page).toHaveURL(/#\/activities$/);
  expect(hub.posts[0].body.startSequence).toEqual([
    { type: 'Command', deviceId: '1', command: 'InputCd', delay: 300 },
    { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
  ]);
});

test('tests the turn-on steps live, as edited and unsaved', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities/2/edit');

  await page.getByRole('button', { name: 'Steps' }).click();
  await page.getByRole('button', { name: 'Delete step 2' }).click();
  await page.getByRole('button', { name: 'Test live' }).click();

  await expect(page.getByText('The Hub ran the steps.')).toBeVisible();
  expect(hub.posts).toEqual([
    {
      path: 'activity-test-sequence',
      body: { steps: [{ type: 'Command', deviceId: '1', command: 'InputCd', delay: 300 }] },
    },
  ]);
});

test('edits and saves both Power Off sequences', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities/-1/edit');

  await page.getByRole('button', { name: 'Add a delay' }).click();
  await page.getByRole('tab', { name: 'When leaving Power Off' }).click();
  await page.getByRole('button', { name: 'Add a command' }).click();
  await page.getByRole('combobox', { name: 'Device' }).selectOption('TV');
  await page.getByRole('combobox', { name: 'Command' }).selectOption('PowerOn');
  await page.getByRole('button', { name: 'Next: Review' }).click();
  await expect(
    page.getByText('Steps: 1 when everything turns off, 1 when leaving Power Off'),
  ).toBeVisible();
  await page.getByRole('button', { name: 'Save activity' }).click();

  await expect(page).toHaveURL(/#\/activities$/);
  expect(hub.posts[0].body).toMatchObject({
    id: '-1',
    startSequence: [{ type: 'Delay', delay: 1000 }],
    stopSequence: [{ type: 'Command', deviceId: '3', command: 'PowerOn' }],
  });
  await expect(
    page.getByText('Steps: 1 when everything turns off, 1 when leaving Power Off'),
  ).toBeVisible();
});

test('starts an activity and turns everything off from the list', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities');

  await page.getByRole('button', { name: 'Start Music' }).click();
  await expect.poll(() => hub.posts.map((post) => post.path)).toEqual(['activity-start']);
  await page.getByRole('button', { name: 'Refresh' }).click();
  await expect(page.getByRole('region', { name: 'Music' })).toContainText('Running now');

  await page.getByRole('button', { name: 'Turn everything off' }).click();
  await expect
    .poll(() => hub.posts.map((post) => post.path))
    .toEqual(['activity-start', 'activity-stop']);
});

test('deletes an activity once confirmed', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities');

  await page.getByRole('button', { name: 'Delete Music' }).click();
  await page
    .getByRole('alertdialog', { name: 'Delete Music?' })
    .getByRole('button', {
      name: 'Delete',
    })
    .click();

  await expect(page.getByText('No activities yet.')).toBeVisible();
  expect(hub.posts).toEqual([{ path: 'activity-delete', body: { id: '2' } }]);
});

/** Two more activities after Music, the first with a name as long as names get. */
function addActivities(hub: Awaited<ReturnType<typeof fakeHub>>) {
  const [music] = hub.activities;
  hub.activities.push(
    { ...music!, id: '3', name: 'Watch a film in the living room', order: 2 },
    { ...music!, id: '4', name: 'Radio', order: 3 },
  );
}

for (const width of [840, 1300, 1728]) {
  test(`has room for each activity's icons at ${width} px`, async ({ page }) => {
    await page.setViewportSize({ width, height: 900 });
    addActivities(await fakeHub(page));
    await page.goto('/#/activities');

    const rows = page.getByRole('list', { name: 'All activities' }).getByRole('listitem');
    await expect(rows).toHaveCount(3);
    for (const row of await rows.all()) {
      const buttons = row.getByRole('button');
      await expect(buttons).toHaveCount(7);
      const boxes = await Promise.all(
        (await buttons.all()).map(async (button) => (await button.boundingBox())!),
      );
      for (const { width, height } of boxes) {
        expect(Math.round(width)).toBeGreaterThanOrEqual(48);
        // The menu's button draws 40 px, with a 48 px target (Button).
        expect(Math.round(height)).toBeGreaterThanOrEqual(40);
      }
      // On one line, with room between Start, the harmless icons and Delete.
      expect(new Set(boxes.map(({ y, height }) => Math.round(y + height / 2))).size).toBe(1);
      const gap = (index: number) => boxes[index + 1]!.x - boxes[index]!.x - boxes[index]!.width;
      expect(gap(0)).toBeGreaterThanOrEqual(24);
      expect(gap(5)).toBeGreaterThanOrEqual(24);
    }
  });
}

test('moves an activity several places by keyboard without losing the focus', async ({ page }) => {
  const hub = await fakeHub(page);
  addActivities(hub);
  await page.goto('/#/activities');

  const down = page.getByRole('button', { name: 'Move Music down' });
  await down.focus();
  await page.keyboard.press('Enter');
  await page.keyboard.press('Enter');

  await expect(down).toBeFocused();
  await expect(down).toHaveAttribute('aria-disabled', 'true');
  const order = () =>
    [...hub.activities].sort((a, b) => a.order - b.order).map((activity) => activity.name);
  await expect.poll(order).toEqual(['Watch a film in the living room', 'Radio', 'Music']);
  await expect(page.getByRole('button', { name: 'Start Music' })).toBeEnabled();
  await expect(down).toBeFocused();

  // And back up by one, from the button beside it.
  await page.keyboard.press('Shift+Tab');
  await page.keyboard.press('Enter');
  await expect(page.getByRole('button', { name: 'Move Music up' })).toBeFocused();
  await expect.poll(order).toEqual(['Watch a film in the living room', 'Music', 'Radio']);
  expect(hub.posts.filter(({ path }) => path !== 'activity-save')).toEqual([]);
});

for (const size of [
  { width: 390, height: 844 },
  { width: 839, height: 900 },
  { width: 844, height: 390 },
])
  test(`keeps the whole menu at ${size.width} × ${size.height}`, async ({ page }) => {
    await page.setViewportSize(size);
    await fakeHub(page);
    await page.goto('/#/activities');

    const row = page.getByRole('list', { name: 'All activities' }).getByRole('listitem');
    await expect(row.getByRole('button')).toHaveCount(2);
    await row.getByRole('button', { name: 'More for Music' }).click();
    await expect(page.getByRole('menuitem')).toHaveText([
      'Edit',
      'Change icon',
      'Duplicate',
      'Move up',
      'Move down',
      'Delete',
    ]);
  });

test('asks before leaving the editor with unsaved changes', async ({ page }) => {
  await fakeHub(page);
  await page.goto('/#/activities');
  await page.getByRole('button', { name: 'Edit Music' }).click();

  await page.getByRole('textbox', { name: 'Name' }).fill('Records');
  await page.getByRole('link', { name: 'Devices' }).first().click();

  const dialog = page.getByRole('alertdialog', { name: 'Discard changes?' });
  await expect(dialog).toBeVisible();
  await dialog.getByRole('button', { name: 'Keep editing' }).click();
  await expect(page.getByRole('textbox', { name: 'Name' })).toHaveValue('Records');
});

test('simulates a transition from Power off and back, for every role', async ({ page }) => {
  await fakeHub(page, 'user');
  await page.addInitScript(() => localStorage.setItem('harmony-ng.session.token', 'hht_e2e'));
  await page.goto('/#/activities');

  await page.getByText('Transition preview').click();
  await expect(page.getByRole('combobox', { name: 'From' })).toHaveValue('-1');
  await expect(page.getByRole('combobox', { name: 'To' })).toHaveValue('2');
  await page.getByRole('button', { name: 'Simulate' }).click();
  const result = page.getByRole('list').filter({ hasText: 'Switched' });
  // The receiver turns on with the Hub's 500 ms and 1.5 s warm-up (it stores neither), then
  // Music's older text steps: its input and the wait (docs/API.md 4.6).
  await expect(result.getByRole('listitem')).toHaveText([
    /1\. Power on Receiver\s*Send PowerOn to Receiver \(500 ms, at 0\.0 s\)\s*Command/,
    /2\. Warm-up\s*Wait 1,500 ms \(0\.5 s to 2\.0 s\)\s*Delay/,
    /3\. Enter Music\s*Send InputCd to Receiver \(300 ms, at 2\.0 s\)\s*Command/,
    /4\. Enter Music\s*Wait 1,500 ms \(2\.3 s to 3\.8 s\)\s*Delay/,
    /The remote and the app switch to Music at 3\.8 s \(3,800 ms\)\s*Switched/,
  ]);
  await expect(page.getByText('4 steps', { exact: true })).toBeVisible();

  await page.getByRole('combobox', { name: 'From' }).selectOption('Music');
  await page.getByRole('combobox', { name: 'To' }).selectOption('Power Off');
  await page.getByRole('button', { name: 'Simulate' }).click();
  // The receiver has no PowerOff, PowerToggle or Power command: nothing turns it off.
  await expect(result.getByRole('listitem')).toHaveText([
    /The remote and the app switch to Power Off at 0\.0 s \(0 ms\)/,
  ]);
  await expect(page.getByText('0 steps', { exact: true })).toBeVisible();

  await page.getByRole('combobox', { name: 'To' }).selectOption('Music');
  await page.getByRole('button', { name: 'Simulate' }).click();
  // Shown, and announced on its own.
  await expect(page.getByText('Already on this activity: nothing to do.')).toHaveCount(2);
  await page.getByRole('button', { name: 'Close' }).click();
  await expect(page.getByText('Simulated transition')).toHaveCount(0);
  await expect(page.getByRole('button', { name: 'Simulate' })).toBeFocused();
});

test('lets the user role run activities, and not edit them even by address', async ({ page }) => {
  await fakeHub(page, 'user');
  await page.addInitScript(() => localStorage.setItem('harmony-ng.session.token', 'hht_e2e'));
  await page.goto('/#/activities');

  await expect(page.getByRole('button', { name: 'Start Music' })).toBeVisible();
  await expect(page.getByRole('button', { name: 'New activity' })).toHaveCount(0);
  await expect(page.getByRole('button', { name: 'More for Music' })).toHaveCount(0);

  for (const path of ['/#/activities/new', '/#/activities/2/edit', '/#/activities/new/2']) {
    await page.goto(path);
    await expect(page.getByText('This page is for administrators', { exact: false })).toBeVisible();
  }
});

test("keeps a snackbar off the editor's bar, also at the end of the page", async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 700 });
  const hub = await fakeHub(page);
  await page.goto('/#/activities/2/edit');
  await expect(page.getByRole('textbox', { name: 'Name' })).toHaveValue('Music');
  hub.socket!.send(pendingPushEvent(1));
  await page.getByRole('button', { name: 'Push to remote' }).click();
  await scrollToEnd(page);

  const bar = page.locator('.bar').filter({ has: page.getByRole('button', { name: /^Next/ }) });
  await expectSnackbarAbove(page, 'Settings sent to the remotes.', bar);
});

test("keeps the editor's bar above the bottom navigation of a medium window", async ({ page }) => {
  await page.setViewportSize({ width: 700, height: 520 });
  await fakeHub(page);
  await page.goto('/#/activities/2/edit');
  const next = page.getByRole('button', { name: /^Next/ });
  await expect(next).toBeVisible();

  const { y, height } = (await next.boundingBox())!;
  const navigation = (await page.getByRole('navigation', { name: 'Primary' }).boundingBox())!;
  expect(y + height).toBeLessThanOrEqual(navigation.y);
});
