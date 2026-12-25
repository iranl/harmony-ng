import { expect, test, type Locator, type Page, type WebSocketRoute } from '@playwright/test';
import { snapshotWith } from '../../src/test/fixtures/snapshot.ts';
import { rfStatus } from './support/rf-hub.ts';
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

  await page.getByRole('textbox', { name: 'Name' }).fill('Records');
  await page.getByRole('button', { name: 'Review' }).click();
  await expect(page.getByText('Steps: 2 on, 0 off')).toBeVisible();
  await page.getByRole('button', { name: 'Save changes' }).click();

  await expect(page).toHaveURL(/#\/activities$/);
  expect(hub.posts[0].body.startSequence).toEqual([
    { type: 'Command', deviceId: '1', command: 'InputCd', delay: 300 },
    { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
  ]);
});

test('changes one value of an activity and saves it from its step', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.goto('/#/activities/2/edit');

  const save = page.getByRole('button', { name: 'Save changes' });
  await expect(save).toBeDisabled();
  await page.getByRole('textbox', { name: 'Name' }).fill('Records');
  await save.click();

  await expect(page).toHaveURL(/#\/activities$/);
  await expect(page.getByRole('list', { name: 'All activities' })).toContainText('Records');
  expect(hub.posts.map(({ path }) => path)).toEqual(['activity-save']);
});

test('reaches Save with the keyboard, and takes the user to what stops it', async ({ page }) => {
  const hub = await fakeHub(page);
  await page.setViewportSize({ width: 360, height: 780 });
  await page.goto('/#/activities/2/edit');
  await page.getByRole('button', { name: 'Steps' }).click();
  await page.getByRole('button', { name: 'Add a command' }).click();
  await page.getByRole('button', { name: 'Name and icon' }).click();

  const save = page.getByRole('button', { name: 'Save changes' });
  await page.getByRole('button', { name: 'Next: Devices and roles' }).focus();
  await page.keyboard.press('Tab');
  await expect(save).toBeFocused();
  await page.keyboard.press('Enter');

  await expect(page.getByText('Step 5 of 6')).toBeVisible();
  await expect(page.getByRole('alert')).toHaveText('Turn on, step 3: choose a command.');
  // Said in the bar: in sight without scrolling, over a step longer than the window.
  await expect(page.getByRole('alert')).toBeInViewport({ ratio: 1 });
  await expect(page.getByRole('combobox', { name: 'Command' }).last()).toBeFocused();
  expect(hub.posts).toEqual([]);
});

for (const size of [
  { width: 390, height: 780 },
  { width: 740, height: 360 },
  { width: 1280, height: 800 },
]) {
  test(`shows the step that stops Save, clear of the bars, at ${size.width} × ${size.height}`, async ({
    page,
  }) => {
    const hub = await fakeHub(page);
    const mute = { type: 'Command', deviceId: '1', command: 'Mute' };
    hub.activities[0]!.startSequence = Array.from({ length: 9 }, (_, index) =>
      index === 5 ? { ...mute, command: '' } : mute,
    );
    await page.setViewportSize(size);
    await page.goto('/#/activities/2/edit');
    await page.getByRole('textbox', { name: 'Name' }).fill('Records');
    await page.getByRole('button', { name: 'Save changes' }).click();

    await expect(page.getByRole('alert')).toHaveText('Turn on, step 6: choose a command.');
    const command = page.getByRole('combobox', { name: 'Command' }).nth(5);
    await expect(command).toBeFocused();
    // Nothing covers it, the bar with its message included.
    const covered = await command.evaluate((field) => {
      const { left, top, right, bottom } = field.getBoundingClientRect();
      return [top + 1, bottom - 1].some(
        (y) => document.elementFromPoint((left + right) / 2, y) !== field,
      );
    });
    expect(covered).toBe(false);
    expect(hub.posts).toEqual([]);
  });
}

test('keeps a warning on screen after a double click on Save, or Enter held', async ({ page }) => {
  const hub = await fakeHub(page);
  // Without the Receiver, this step uses a device outside the activity.
  hub.activities[0]!.stopSequence = [{ type: 'Command', deviceId: '1', command: 'Mute' }];
  // A phone, where Save stays at the same place on Review.
  await page.setViewportSize({ width: 360, height: 640 });
  const save = page.getByRole('button', { name: 'Save changes' });
  const removeReceiver = async () => {
    await page.goto('/#/activities/2/edit');
    await page.getByRole('button', { name: 'Devices and roles', exact: true }).click();
    await page.getByRole('button', { name: 'Remove Receiver' }).click();
  };

  await removeReceiver();
  await save.dblclick();
  await expect(page.getByText('Step 6 of 6')).toBeVisible();
  await expect(save).toBeEnabled();

  await page.reload();
  await removeReceiver();
  await save.focus();
  await page.keyboard.down('Enter');
  await page.keyboard.down('Enter');
  await page.keyboard.up('Enter');
  await expect(page.getByText('Step 6 of 6')).toBeVisible();
  await expect(save).toBeEnabled();
  expect(hub.posts).toEqual([]);
});

test('keeps Back, Next and Save on one line, in every language', async ({ page }) => {
  await fakeHub(page);
  await page.setViewportSize({ width: 360, height: 780 });
  await page.goto('/#/activities/2/edit');
  for (const locale of ['de', 'en', 'es', 'fr', 'it', 'nb', 'nl', 'nn']) {
    await page.evaluate((code) => localStorage.setItem('harmony-ng.locale', code), locale);
    await page.reload();
    await expect(page.locator('html')).toHaveAttribute('lang', locale);
    await page.locator('.wizard-steps button').nth(1).click();

    const buttons = page.locator('.wizard .bar button');
    await expect(buttons).toHaveCount(3);
    // The phone, then the narrowest window with the long labels.
    for (const width of [360, 840]) {
      await page.setViewportSize({ width, height: 780 });
      const tops = await buttons.evaluateAll((all) =>
        all.map((b) => b.getBoundingClientRect().top),
      );
      expect(new Set(tops).size, `lines in ${locale} at ${width} px`).toBe(1);
    }
    await page.setViewportSize({ width: 360, height: 780 });
  }
});

test('sets when a step is done and what its failure does with the keyboard, on a phone', async ({
  page,
}) => {
  const hub = await fakeHub(page);
  const home = { type: 'Command', deviceId: '9', command: 'InputTv' };
  hub.activities[0]!.startSequence = [home];
  await page.route('**/api/inventory', (route) =>
    route.fulfill({
      json: {
        devices: [...devices, { id: '9', name: 'Player', type: 'BT', commands: ['InputTv'] }],
      },
    }),
  );
  await page.routeWebSocket('**/ws', (socket) => socket.send(JSON.stringify(snapshotWith('fsm'))));
  await page.setViewportSize({ width: 360, height: 780 });
  await page.goto('/#/activities/2/edit');
  await page.getByRole('button', { name: 'Steps', exact: true }).click();

  await page.getByRole('spinbutton', { name: 'Wait after (ms)' }).focus();
  const line = page.locator('summary');
  await expect(async () => {
    await page.keyboard.press('Tab');
    await expect(line).toBeFocused({ timeout: 100 });
  }).toPass();
  await expect(line).toHaveText('When it is done, and if it fails');
  await page.keyboard.press('Enter');
  await page.keyboard.press('Tab');
  const done = page.getByRole('combobox', { name: 'The step is done' });
  await expect(done).toBeFocused();
  await done.selectOption('Once the device confirms it');
  await page.keyboard.press('Tab');
  const fails = page.getByRole('combobox', { name: 'If it fails' });
  await expect(fails).toBeFocused();
  await fails.selectOption('Send it once more');
  await expect(line).toHaveText('Waits for confirmation · Sent again if it fails');
  const overflow = await page.evaluate(
    () => document.documentElement.scrollWidth - document.documentElement.clientWidth,
  );
  expect(overflow).toBe(0);

  await page.getByRole('button', { name: 'Save changes' }).click();
  await expect(page).toHaveURL(/#\/activities$/);
  expect(hub.posts[0]!.body.startSequence).toEqual([
    { ...home, complete: 'acked', on_fail: 'retry' },
  ]);
});

test('waits for the state of a device that has a source, on a phone', async ({ page }) => {
  const hub = await fakeHub(page);
  const step = { type: 'Command', deviceId: '3', command: 'InputHdmi1' };
  hub.activities[0]!.startSequence = [step];
  const inputs = [{ name: 'HDMI 1', command: 'InputHdmi1' }];
  await page.route('**/api/inventory', (route) =>
    route.fulfill({
      json: {
        devices: devices.map((device) =>
          device.id === '3' ? { ...device, stateSource: 'ha', inputs } : device,
        ),
      },
    }),
  );
  await page.routeWebSocket('**/ws', (socket) => socket.send(JSON.stringify(snapshotWith('fsm'))));
  await page.setViewportSize({ width: 360, height: 780 });
  await page.goto('/#/activities/2/edit');
  await page.getByRole('button', { name: 'Steps', exact: true }).click();

  const line = page.locator('summary');
  await line.click();
  await page
    .getByRole('combobox', { name: 'The step is done' })
    .selectOption('Once the device’s state shows it');
  await expect(line).toHaveText('Waits for the state “Input HDMI 1”');
  const time = page.getByRole('spinbutton', { name: 'For at most (seconds)' });
  await time.fill('20');
  await time.press('Tab');
  const overflow = await page.evaluate(
    () => document.documentElement.scrollWidth - document.documentElement.clientWidth,
  );
  expect(overflow).toBe(0);

  await page.getByRole('button', { name: 'Save changes' }).click();
  await expect(page).toHaveURL(/#\/activities$/);
  expect(hub.posts[0]!.body.startSequence).toEqual([
    { ...step, complete: 'verified', verify: { condition: 'input=HDMI 1', timeout_ms: 20000 } },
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

test('makes a condition with a step in a branch, also on a small phone', async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 720 });
  const hub = await fakeHub(page);
  await page.routeWebSocket('**/ws', (socket) =>
    socket.send(JSON.stringify(snapshotWith('fsm', 'step_conditions'))),
  );
  await page.goto('/#/activities/2/edit');
  await page.getByRole('button', { name: 'Steps', exact: true }).click();
  await page.getByRole('button', { name: 'Add a condition' }).click();
  await page.getByRole('combobox', { name: 'Comparison' }).selectOption('Is not');
  await page
    .getByRole('combobox', { name: 'If the state is not known' })
    .selectOption('Run “Otherwise”');
  const then = page.getByRole('region', { name: 'Step 3: Then' });
  await then.getByRole('button', { name: 'Add a command' }).click();
  await then.getByRole('combobox', { name: 'Command' }).selectOption('Mute');
  await then.getByRole('button', { name: 'Add a delay' }).click();
  await then.getByRole('button', { name: 'Move step 3.2 up' }).click();
  // Nothing sticks out to the side, which would scroll the whole page.
  expect(
    await page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth),
  ).toBeLessThanOrEqual(0);

  await page.getByRole('button', { name: 'Save changes' }).click();
  // The receiver has no state source, which Review says first.
  await expect(page.getByText(/^Turn on, step 3: the Hub does not know the state/)).toBeVisible();
  await page.getByRole('button', { name: 'Save changes' }).click();
  await expect(page.getByText('Music saved')).toBeVisible();
  const saved = hub.posts.find(({ path }) => path === 'activity-save')!.body;
  expect((saved.startSequence as unknown[])[2]).toEqual({
    type: 'If',
    when: { not: { deviceId: '1', is: 'on', at: 'start' } },
    on_unknown: 'else',
    then: [
      { type: 'Delay', deviceId: '0', command: '', delay: 1000 },
      { type: 'Command', deviceId: '1', command: 'Mute' },
    ],
    else: [],
  });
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
  await page.getByRole('button', { name: 'Save changes' }).click();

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

for (const [width, height] of [
  [768, 600],
  [1440, 900],
] as const) {
  test(`has no activity bar over the pages that configure, at ${width} px`, async ({ page }) => {
    await page.setViewportSize({ width, height });
    await fakeHub(page);
    const bar = page.getByRole('region', { name: 'Activities', exact: true });
    await page.goto('/#/remote');
    await expect(bar).toBeVisible();

    for (const path of [
      '/activities',
      '/activities/2/edit',
      '/devices',
      '/devices/1',
      '/settings',
      '/settings/app',
    ]) {
      await page.goto(`/#${path}`);
      await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
      await expect(bar).toHaveCount(0);
    }
    // What the bar did there is on the Activities page itself.
    await page.goto('/#/activities');
    await page.getByRole('button', { name: 'Start Music' }).press('Enter');
    await page.getByRole('button', { name: 'Refresh' }).click();
    const running = page.getByRole('region', { name: 'Music' });
    await expect(running).toContainText('Running now');
    await running.getByRole('button', { name: 'Turn off' }).press('Enter');
    await page.getByRole('button', { name: 'Refresh' }).click();
    await expect(page.getByRole('heading', { name: 'Everything’s off' })).toBeVisible();
  });
}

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

  await page.getByRole('link', { name: /^Music/ }).click();
  await page.getByRole('button', { name: 'More for Music' }).click();
  await page.getByRole('menuitem', { name: 'Delete' }).click();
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

/** The rows of the activities in any language, without Power Off (activity -1). */
const activityRows = (page: Page) =>
  page
    .getByRole('listitem')
    .filter({ has: page.locator('a[href^="#/activities/"]:not([href*="-1"])') });

/** The room an activity's row leaves its actions, the remote's keys included. */
async function expectRoom(page: Page) {
  const rows = activityRows(page);
  for (const row of await rows.all()) {
    // Start, then Buttons, Move up and Move down.
    const buttons = row.getByRole('button');
    await expect(buttons).toHaveCount(4);
    const boxes = await Promise.all((await buttons.all()).map(async (one) => (await box(one))!));
    // On one line, inside the row, with room between Start and the others.
    expect(new Set(boxes.map(({ y, height }) => Math.round(y + height / 2))).size).toBe(1);
    const [name, whole] = [(await box(row.getByRole('link')))!, (await box(row))!];
    expect(boxes[3]!.x + boxes[3]!.width).toBeLessThanOrEqual(whole.x + whole.width);
    const gap = (index: number) => boxes[index + 1]!.x - boxes[index]!.x - boxes[index]!.width;
    expect(gap(0)).toBeGreaterThanOrEqual(24);
    // A click that just misses Start is not on the row's link either.
    expect(boxes[0]!.x - name.x - name.width).toBeGreaterThanOrEqual(8);
    // Each one is hit 23 px away from its middle, on every side.
    for (const button of await buttons.all())
      expect(
        await button.evaluate((element) => {
          const { x, y, width, height } = element.getBoundingClientRect();
          const [middleX, middleY] = [x + width / 2, y + height / 2];
          return [
            [-23, 0],
            [23, 0],
            [0, -23],
            [0, 23],
          ].every(([dx, dy]) =>
            element.contains(document.elementFromPoint(middleX + dx!, middleY + dy!)),
          );
        }),
      ).toBe(true);
    // The longest name takes two lines at most.
    const title = row.locator('.title');
    const lines = await title.evaluate(
      (element) =>
        element.getBoundingClientRect().height / parseFloat(getComputedStyle(element).lineHeight),
    );
    expect(Math.round(lines)).toBeLessThanOrEqual(2);
  }
}

const box = (locator: Locator) => locator.boundingBox();

async function withRemote(page: Page) {
  const hub = await fakeHub(page);
  addActivities(hub);
  await page.goto('/#/activities');
  await expect(activityRows(page)).toHaveCount(3);
  hub.socket!.send(JSON.stringify({ type: 'rf_status', ...rfStatus() }));
  return hub;
}

for (const width of [840, 1300, 1728]) {
  test(`has room for each activity's icons at ${width} px`, async ({ page }) => {
    await page.setViewportSize({ width, height: 800 });
    await withRemote(page);
    await expectRoom(page);
  });
}

for (const locale of ['de', 'es', 'fr', 'it', 'nb', 'nl', 'nn'])
  test.describe(`in ${locale}`, () => {
    test.use({ locale, viewport: { width: 840, height: 800 } });

    test("has room for each activity's icons on the narrowest wide window", async ({ page }) => {
      await withRemote(page);
      await expectRoom(page);
    });
  });

test('opens the keys of an activity from its row in two clicks', async ({ page }) => {
  const hub = await withRemote(page);
  await page.goto('/#/settings');

  await page.getByRole('link', { name: 'Activities', exact: true }).click();
  await page.getByRole('button', { name: 'Buttons of Music' }).click();

  await expect(page).toHaveURL(/#\/settings\/remotes\/1\/buttons\/2$/);
  expect(hub.posts).toEqual([]);
});

for (const width of [390, 1300])
  test(`opens the editor from the row, not from beside a button, at ${width} px`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height: 900 });
    const hub = await fakeHub(page);
    await page.goto('/#/activities');

    const row = page.getByRole('list', { name: 'All activities' }).getByRole('listitem');
    const start = (await box(row.getByRole('button', { name: 'Start Music' })))!;
    const whole = (await box(row))!;
    // Just before Start, then above and below it.
    await page.mouse.click(start.x - 6, start.y + start.height / 2);
    await page.mouse.click(start.x + start.width / 2, whole.y + 2);
    await page.mouse.click(start.x + start.width / 2, whole.y + whole.height - 2);
    await expect(page).toHaveURL(/#\/activities$/);

    await row.getByRole('link', { name: /^Music/ }).press('Enter');
    await expect(page).toHaveURL(/#\/activities\/2\/edit$/);
    await page.goBack();
    await row.getByText('Music').click();
    await expect(page).toHaveURL(/#\/activities\/2\/edit$/);
    // The chevron, up to the end of the row.
    await page.goBack();
    await expect(row.getByRole('button', { name: 'Start Music' })).toBeVisible();
    await page.mouse.click(whole.x + whole.width - 4, whole.y + whole.height / 2);
    await expect(page).toHaveURL(/#\/activities\/2\/edit$/);
    expect(hub.posts).toEqual([]);
  });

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
  { width: 1024, height: 1366 },
  { width: 844, height: 390 },
])
  test(`has Start and the chevron alone at ${size.width} × ${size.height}, and the moves with Reorder`, async ({
    page,
  }) => {
    await page.setViewportSize(size);
    const hub = await withRemote(page);

    const row = activityRows(page).first();
    await expect(row.getByRole('button')).toHaveAccessibleName('Start Music');
    await page.getByRole('button', { name: 'Reorder' }).click();
    await row.getByRole('button', { name: 'Move Music down' }).click();

    await expect(row.locator('.title')).toHaveText('Watch a film in the living room');
    await expect.poll(() => hub.posts.length).toBe(2);
    await page.locator('a[aria-hidden="true"][href="#/activities/2/edit"]').click();
    await expect(page).toHaveURL(/#\/activities\/2\/edit$/);
  });

test('asks before leaving the editor with unsaved changes', async ({ page }) => {
  await fakeHub(page);
  await page.goto('/#/activities');
  await page.getByRole('link', { name: /^Music/ }).click();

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
  await expect(page.getByRole('link', { name: /^Music/ })).toHaveCount(0);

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

test("keeps the editor's bar at the bottom of a medium window, beside the rail", async ({
  page,
}) => {
  await page.setViewportSize({ width: 700, height: 520 });
  await fakeHub(page);
  await page.goto('/#/activities/2/edit');
  const next = page.getByRole('button', { name: /^Next/ });
  await expect(next).toBeVisible();

  const { x, y, height } = (await next.boundingBox())!;
  const navigation = (await page.getByRole('navigation', { name: 'Primary' }).boundingBox())!;
  expect(y + height).toBeLessThanOrEqual(520);
  expect(x).toBeGreaterThanOrEqual(navigation.x + navigation.width);
});
