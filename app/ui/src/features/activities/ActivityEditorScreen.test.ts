import { render, screen, waitFor, within } from '@testing-library/svelte';
import { tick } from 'svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import {
  SNACKBAR_ACTION_DURATION,
  SnackbarService,
  appSnackbar,
} from '../../lib/components/snackbar.svelte.js';
import type { RouteParams } from '../../lib/router/match';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import type { ActivitySaveRequest } from '../../lib/services/activities';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { InventoryStore } from '../../lib/services/inventory.svelte';
import type { Activity, Inventory, RemoteSlotMap, RfStatusEvent } from '../../lib/services/types';
import { rfStatusFixture, rfStatusStoppedFixture } from '../../test/fixtures/rfStatus';
import { snapshotWith } from '../../test/fixtures/snapshot';
import { configHub } from '../../test/harness/config-hub.svelte';
import { holdNextCall } from '../../test/mock-hub-http';
import ActivityEditorHost from '../../test/harness/ActivityEditorHost.svelte';
import { appHubHttp } from '../../lib/services/app-hub';
import { LiveTest } from './editor/live-test.svelte';

const inventory: Inventory = {
  devices: [
    {
      id: '1',
      name: 'Receiver',
      type: 'AV Receiver',
      commands: ['InputGame', 'InputCd', 'VolumeUp', 'VolumeDown', 'Mute'],
    },
    {
      id: '3',
      name: 'TV',
      type: 'Television',
      commands: ['PowerOn', 'InputHdmi1', 'InputHdmi2', 'ChannelUp', 'ChannelDown', 'Mute'],
    },
    {
      id: '5',
      name: 'Console',
      type: 'Game Console',
      commands: ['PowerToggle', 'Home', 'DirectionUp', 'DirectionDown', 'Select', 'Back', 'Play'],
    },
    { id: '7', name: 'Lamp', type: 'Light', commands: ['InputScene'] },
  ],
};

const music: Activity = {
  id: '2',
  name: 'Music',
  type: 'ListenToMusic',
  icon: 'music.png',
  order: 2,
  deviceIds: ['1'],
  // Steps of an older generation, stored as text (docs/UI_INVENTORY.md 6.14).
  startSequence: 'IRCommand|1|InputCd|300\nDelay|0|1500\nSwitched',
  stopSequence: [{ type: 'Command', deviceId: '1', command: 'InputCd', hold: 1200, extra: 'kept' }],
};

/** A Hub that stores what it is sent and lists it back, as docs/API.md 4.1 and 4.6 say. */
function fakeHub(
  stored: Activity[],
  options: {
    refuse?: boolean;
    forget?: boolean;
    dropSteps?: boolean;
    testAnswer?: () => Promise<unknown>;
    /** The button maps of the slots, docs/API.md 7.6. */
    maps?: Record<number, RemoteSlotMap>;
    /** Slots whose map save the Hub refuses. */
    refuseMaps?: number[];
  } = {},
) {
  let activities = [...stored];
  const saves: ActivitySaveRequest[] = [];
  const mapSaves: Array<{ slot: number; map: RemoteSlotMap }> = [];
  const posts: string[] = [];
  const slotOf = (path: string) => Number(new URLSearchParams(path.split('?')[1]).get('slot'));
  const http = {
    get: vi.fn(async (path: string) => {
      if (path === '/api/inventory') return inventory;
      if (path === '/api/rf/status') return rfStatusFixture;
      if (path === '/api/icons' || path === '/api/custom-icons') return [];
      if (path.startsWith('/api/rf-mapping')) {
        return structuredClone(options.maps?.[slotOf(path)] ?? { activities: {} });
      }
      return { activities, currentId: '-1', state: 0 };
    }),
    post: vi.fn(async (path: string, body: { id?: string } & ActivitySaveRequest) => {
      posts.push(path);
      if (path.startsWith('/api/rf-mapping-save')) {
        const slot = slotOf(path);
        if (options.refuseMaps?.includes(slot)) throw new HubError('http', 'Mapping too large');
        mapSaves.push({ slot, map: body as unknown as RemoteSlotMap });
        return { ok: true };
      }
      if (options.refuse) throw new HubError('http', 'Activity file too large');
      // Test Live (docs/API.md 4.8): the steps run, nothing is stored.
      if (path === '/api/activity-test-sequence') {
        return options.testAnswer ? options.testAnswer() : { ok: true, executed: 1 };
      }
      if (path === '/api/activity-delete') {
        activities = activities.filter((activity) => activity.id !== body.id);
        return { ok: true };
      }
      saves.push(body);
      if (options.forget) return { ok: true };
      const id = body.id ?? String(activities.length + 10);
      activities = [
        ...activities.filter((activity) => activity.id !== id),
        { ...(body as Activity), id, ...(options.dropSteps && { startSequence: [] }) },
      ];
      return { ok: true };
    }),
  };
  return { http, saves, mapSaves, posts };
}

interface OpenOptions {
  /** 'app' mounts the editor as the app does, on the app's Test Live. */
  liveTest?: Pick<LiveTest, 'running' | 'waiting' | 'run'> | 'app';
  rfStatus?: RfStatusEvent | null;
}

function open(
  params: RouteParams,
  hub = fakeHub([music]),
  { liveTest, rfStatus = rfStatusFixture }: OpenOptions = {},
) {
  const router = createRouter();
  const back = vi.spyOn(router, 'back').mockImplementation(() => undefined);
  const snackbar = new SnackbarService();
  const http = hub.http as unknown as HubHttpClient;
  const store = configHub();
  store.rfStatus = rfStatus;
  const { rerender, unmount } = render(ActivityEditorHost, {
    context: routerContext(router),
    props: {
      params,
      http,
      snackbar,
      ...(liveTest !== 'app' && { liveTest: liveTest ?? new LiveTest(http, snackbar) }),
      hub: store,
      inventory: new InventoryStore(
        { ...hub.http, baseUrl: '' } as unknown as HubHttpClient,
        store,
      ),
    },
  });
  return { ...hub, back, snackbar, rerender, unmount, router, store };
}

const next = (name: RegExp | string = /^Next/) =>
  userEvent.click(screen.getByRole('button', { name }));

/** Picks an entry of the top bar's menu, what is done with Music as a whole. */
async function pick(entry: string) {
  await userEvent.click(screen.getByRole('button', { name: 'More for Music' }));
  await userEvent.click(screen.getByRole('menuitem', { name: entry }));
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('ActivityEditorScreen, a new activity', () => {
  it('walks the six steps and saves what was chosen, read back from the Hub', async () => {
    const { saves, mapSaves, back, snackbar } = open({});

    expect(await screen.findByText('Step 1 of 6')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Inputs' })).toBeDisabled();

    // A name is needed before going on.
    await next('Next: Devices and roles');
    expect(screen.getByText('Give the activity a name.')).toBeInTheDocument();
    expect(screen.getByText('Step 1 of 6')).toBeInTheDocument();
    await userEvent.type(screen.getByRole('textbox', { name: 'Name' }), 'Play');
    await userEvent.click(screen.getByRole('radio', { name: 'Game' }));
    await next('Next: Devices and roles');

    // Devices in power-on order.
    expect(screen.getByRole('heading', { name: 'Which devices does it use?' })).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Add Console' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add TV' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add Receiver' }));
    await userEvent.click(screen.getByRole('button', { name: 'Power on TV earlier' }));
    expect(screen.getByText('1. TV')).toBeInTheDocument();
    expect(screen.getByText('Turned on with PowerOn, off with PowerOff')).toBeInTheDocument();
    await next('Next: Inputs');

    // The receiver's input is proposed after the console; the TV's is left to the user.
    expect(
      await screen.findByText('We filled these in from the devices you picked. 1 of 2 set.'),
    ).toBeInTheDocument();
    const receiver = screen.getByRole('radiogroup', { name: 'Receiver' });
    expect(within(receiver).getByRole('radio', { name: 'InputGame' })).toBeChecked();
    await userEvent.click(
      within(screen.getByRole('radiogroup', { name: 'TV' })).getByRole('radio', {
        name: 'InputHdmi2',
      }),
    );
    await next('Next: Buttons');

    // Each set of keys goes to the device with most of its commands, a source before the TV.
    expect(
      await screen.findByText('We filled these in from the devices you picked. 10 of 37 keys set.'),
    ).toBeInTheDocument();
    expect(screen.getByRole('combobox', { name: 'Volume' })).toHaveValue('1');
    expect(screen.getByRole('combobox', { name: 'Navigation and menus' })).toHaveValue('5');
    expect(screen.getByRole('combobox', { name: 'Channels' })).toHaveValue('3');
    expect(screen.getByRole('combobox', { name: 'Number keys' })).toHaveValue('');
    expect(screen.getByText('Keys: Volume up, Volume down, Mute')).toBeInTheDocument();
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Playback' }), '');
    await next('Next: Steps');
    await next('Next: Review');
    expect(
      screen.getByText('Volume: Receiver · Navigation and menus: Console · Channels: TV'),
    ).toBeInTheDocument();

    // The turn-on steps came from the inputs, announced as such; their line opens them.
    expect(
      await screen.findByText('We filled these in from the devices you picked. 2 of 2 set.'),
    ).toBeInTheDocument();
    expect(screen.getByText('3 devices')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: /^Steps Steps: 2 on, 0 off/ }));
    expect(screen.getByText('Step 5 of 6')).toBeInTheDocument();

    // A held key and a delay after the inputs.
    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    const added = within(screen.getByRole('list', { name: 'Turn on' })).getAllByRole('listitem')[2];
    await userEvent.selectOptions(within(added).getByRole('combobox', { name: 'Device' }), '5');
    await userEvent.selectOptions(within(added).getByRole('combobox', { name: 'Command' }), 'Home');
    await userEvent.selectOptions(within(added).getByRole('combobox', { name: 'Press' }), 'hold');
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    expect(screen.getByText('Steps: 4 on, 0 off')).toBeInTheDocument();
    await next('Save activity');

    expect(saves).toEqual([
      {
        type: 'Custom',
        name: 'Play',
        icon: 'game.png',
        order: 3,
        deviceIds: ['3', '5', '1'],
        startSequence: [
          { type: 'Command', deviceId: '1', command: 'InputGame' },
          { type: 'Command', deviceId: '3', command: 'InputHdmi2' },
          { type: 'Command', deviceId: '5', command: 'Home', hold: 2000 },
          { type: 'Delay', deviceId: '0', command: '', delay: 1000 },
        ],
        stopSequence: [],
      },
    ]);
    // Its keys go to both paired remotes, under the id the Hub gave the activity. As the
    // remote's only activity, it would be every activity's fallback: an empty "-1" keeps it its own.
    const bind = (deviceId: string, command: string) => ({
      type: 'command',
      action: 'device_cmd',
      deviceId,
      command,
    });
    const keys = {
      VolumeUp: bind('1', 'VolumeUp'),
      VolumeDown: bind('1', 'VolumeDown'),
      VolumeMute: bind('1', 'Mute'),
      DirectionUp: bind('5', 'DirectionUp'),
      DirectionDown: bind('5', 'DirectionDown'),
      Select: bind('5', 'Select'),
      Back: bind('5', 'Back'),
      ChannelUp: bind('3', 'ChannelUp'),
      ChannelDown: bind('3', 'ChannelDown'),
    };
    expect(mapSaves).toEqual(
      [1, 2].map((slot) => ({
        slot,
        map: { activities: { '-1': {}, '11': keys }, devices: {}, layers: {} },
      })),
    );
    expect(snackbar.current?.message).toBe('Play saved');
    expect(back).toHaveBeenCalledWith('/activities');
  });

  it('puts the steps back as they were when the proposed inputs are undone', async () => {
    const { saves } = open({});
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), 'Play');
    await next();
    await userEvent.click(screen.getByRole('button', { name: 'Add Console' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add Receiver' }));
    await next();

    await userEvent.click(screen.getByRole('button', { name: 'Undo' }));
    expect(screen.queryByRole('button', { name: 'Undo' })).toBeNull();
    await next('Next: Buttons');
    await next('Next: Steps');
    await next('Next: Review');
    await next('Save activity');

    expect(saves[0].startSequence).toEqual([]);
  });

  it('keeps the steps added by hand when the proposed inputs are undone in Review', async () => {
    const { saves } = open({});
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), 'Play');
    await next();
    await userEvent.click(screen.getByRole('button', { name: 'Add Console' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add Receiver' }));
    await next();
    await next('Next: Buttons');
    await next('Next: Steps');
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await next('Next: Review');
    await userEvent.click(screen.getByRole('button', { name: 'Undo' }));
    await next('Save activity');

    expect(saves[0].startSequence).toEqual([
      { type: 'Delay', deviceId: '0', command: '', delay: 1000 },
    ]);
  });

  it('undoes every proposal back to the steps from before the first one', async () => {
    const { saves } = open({});
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), 'Play');
    await next();
    await userEvent.click(screen.getByRole('button', { name: 'Add Console' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add Receiver' }));
    await next();
    await next('Back');
    await userEvent.click(screen.getByRole('button', { name: 'Add Lamp' }));
    await next();
    expect(
      await screen.findByText('We filled these in from the devices you picked. 2 of 2 set.'),
    ).toBeInTheDocument();

    await userEvent.click(await screen.findByRole('button', { name: 'Undo' }));
    await next('Next: Buttons');
    await next('Next: Steps');
    await next('Next: Review');
    await next('Save activity');

    expect(saves[0].startSequence).toEqual([]);
  });

  it('keeps the input and shows the Hub’s message when the save is refused', async () => {
    const { back, snackbar } = open({ id: '2' }, fakeHub([music], { refuse: true }));
    const name = await screen.findByRole('textbox', { name: 'Name' });
    await userEvent.clear(name);
    await userEvent.type(name, 'Records');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    expect(
      await screen.findByText('The Hub did not save the activity: Activity file too large'),
    ).toBeInTheDocument();
    // The banner says it on the editor the user is on: no snackbar besides.
    expect(snackbar.current).toBeNull();
    expect(back).not.toHaveBeenCalled();
    await userEvent.click(screen.getByRole('button', { name: 'Name and icon' }));
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Records');
  });

  it('does not close when the Hub did not store the activity', async () => {
    const { back } = open({}, fakeHub([], { forget: true }));
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), 'Play');
    for (let i = 0; i < 5; i++) await next();
    await next('Save activity');

    expect(
      await screen.findByText(
        'The Hub did not save the activity: the Hub did not store it as it was sent',
      ),
    ).toBeInTheDocument();
    expect(back).not.toHaveBeenCalled();
  });
});

describe('ActivityEditorScreen, an existing activity', () => {
  it('takes an icon from the full picker, beyond the 28 of the list', async () => {
    const { saves } = open({ id: '2' });
    await screen.findByDisplayValue('Music');

    await userEvent.click(screen.getByRole('button', { name: 'More icons' }));
    const sheet = screen.getByRole('dialog', { name: 'Icon' });
    await userEvent.type(within(sheet).getByRole('searchbox', { name: 'Search icons' }), '212.png');
    await userEvent.click(await within(sheet).findByRole('radio', { name: /^Window Blinds/ }));
    expect(screen.queryByRole('dialog', { name: 'Icon' })).toBeNull();
    // Not one of the list's 28: the list shows it as the current icon.
    expect(screen.getByRole('radio', { name: 'Current icon' })).toBeChecked();

    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');
    expect(saves[0]).toMatchObject({ id: '2', icon: '212.png' });
  });

  it('opens on every step and saves the old text steps back without losing any', async () => {
    const { saves } = open({ id: '2' });

    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    expect(screen.getByText('Steps: 3 on, 1 off')).toBeInTheDocument();
    await next('Save changes');

    expect(saves).toEqual([
      {
        id: '2',
        name: 'Music room',
        type: 'ListenToMusic',
        icon: 'music.png',
        order: 2,
        deviceIds: ['1'],
        startSequence: [
          { type: 'Command', deviceId: '1', command: 'InputCd', delay: 300 },
          { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
          { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
        ],
        stopSequence: [
          { type: 'Command', deviceId: '1', command: 'InputCd', hold: 1200, extra: 'kept' },
        ],
      },
    ]);
  });

  it('saves the display order, a later power-on and the Switched point added back', async () => {
    const { saves } = open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'More: Display order' }));
    await userEvent.click(screen.getByRole('button', { name: 'More: Display order' }));

    await userEvent.click(screen.getByRole('button', { name: 'Devices and roles' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add TV' }));
    expect(screen.getByRole('button', { name: 'Power on TV later' })).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Power on Receiver later' }));
    expect(screen.getByText('1. TV')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    expect(screen.queryByRole('button', { name: 'Add the Switched point' })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Delete step 3' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add the Switched point' }));
    // One Switched point a sequence: it is offered no more.
    expect(screen.queryByRole('button', { name: 'Add the Switched point' })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    expect(saves[0]).toMatchObject({ order: 4, deviceIds: ['3', '1'] });
    expect(saves[0].startSequence).toEqual([
      { type: 'Command', deviceId: '1', command: 'InputCd', delay: 300 },
      { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
      { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
    ]);
  });

  it('has the steps before Review, whose line opens them', async () => {
    open({ id: '2' });
    await screen.findByDisplayValue('Music');

    const tabs = within(screen.getByRole('navigation', { name: 'Editor steps' }));
    expect(tabs.getAllByRole('button').map((tab) => tab.textContent?.trim())).toEqual([
      'Name and icon',
      'Devices and roles',
      'Inputs',
      'Buttons',
      'Steps',
      'Review',
    ]);
    await userEvent.click(tabs.getByRole('button', { name: 'Review' }));
    await userEvent.click(screen.getByRole('button', { name: /^Steps Steps: 3 on, 1 off/ }));

    expect(tabs.getByRole('button', { name: 'Steps' })).toHaveAttribute('aria-current', 'step');
    expect(screen.getByRole('heading', { name: 'What else should happen?' })).toBeInTheDocument();
    await next('Next: Review');
    expect(screen.getByRole('button', { name: 'Save changes' })).toBeInTheDocument();
  });

  it('says when a step replaces a device’s own power steps, and still saves', async () => {
    const toggle = { type: 'Command', deviceId: '5', command: 'PowerToggle' };
    const game: Activity = {
      ...music,
      deviceIds: ['5'],
      startSequence: [],
      stopSequence: [toggle],
    };
    const { saves } = open({ id: '2' }, fakeHub([game]));
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    expect(screen.queryByText(/^Console: a step here/)).toBeNull();

    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    expect(
      await screen.findByText(
        'Console: a step here turns it off, so its own turn-off steps are not used.',
      ),
    ).toBeInTheDocument();

    await userEvent.click(screen.getByRole('tab', { name: 'Turn on' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'PowerToggle');
    expect(
      await screen.findByText(
        'Console: a step here turns it on, so its own turn-on steps and warm-up time are not used.',
      ),
    ).toBeInTheDocument();

    await next('Next: Review');
    await next('Save changes');
    expect(saves[0]).toMatchObject({ startSequence: [toggle], stopSequence: [toggle] });
  });

  it('edits a step: tap or hold, hold time, wait, move and delete', async () => {
    const { saves } = open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));

    await userEvent.click(screen.getByRole('button', { name: 'Move step 3 up' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete step 3' }));
    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    const step = within(screen.getByRole('list', { name: 'Turn off' })).getByRole('listitem');
    await userEvent.click(within(step).getByRole('button', { name: 'More: Hold (seconds)' }));
    await userEvent.click(within(step).getByRole('button', { name: 'More: Wait after (ms)' }));
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    expect(saves[0].startSequence).toEqual([
      { type: 'Command', deviceId: '1', command: 'InputCd', delay: 300 },
      { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
    ]);
    expect(saves[0].stopSequence).toEqual([
      { type: 'Command', deviceId: '1', command: 'InputCd', hold: 1300, delay: 50, extra: 'kept' },
    ]);
  });

  it('only shows an If step while the Hub does not run them, and saves it as it came', async () => {
    const condition = {
      type: 'If',
      when: { any: [{ deviceId: '3', is: 'on', assumed: true, wait_ms: 500 }] },
      on_unknown: 'else',
      then: [],
      else: [{ type: 'Command', deviceId: '3', command: 'InputHdmi1', delay: 700 }],
      later: { a: [1] },
    };
    const start = [{ type: 'Command', deviceId: '1', command: 'InputCd' }, condition];
    const { saves } = open(
      { id: '2' },
      fakeHub([{ ...music, deviceIds: ['1', '3'], startSequence: start }]),
    );
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));

    const [command, line] = within(screen.getByRole('list', { name: 'Turn on' })).getAllByRole(
      'listitem',
    );
    expect(line).toHaveTextContent('Step 2: condition');
    expect(within(line!).queryByRole('combobox')).toBeNull();
    // Not offered for another step, and not in a test: the Hub decides it only during a switch.
    const kinds = within(command!).getByRole('combobox', { name: 'Step 1' });
    expect(
      within(kinds)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['Command', 'Delay', 'Switched']);
    expect(screen.getByRole('button', { name: 'Test live' })).toBeDisabled();

    await userEvent.click(screen.getByRole('button', { name: 'Move step 2 up' }));
    await userEvent.click(screen.getByRole('button', { name: 'More: Wait after (ms)' }));
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    expect(saves[0]!.startSequence).toEqual([
      condition,
      { type: 'Command', deviceId: '1', command: 'InputCd', delay: 50 },
    ]);
  });

  it('makes a condition with a step in a branch, on a Hub that runs them', async () => {
    const { saves, store } = open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    expect(screen.queryByRole('button', { name: 'Add a condition' })).toBeNull();
    store.snapshot = snapshotWith('step_conditions');
    await userEvent.click(await screen.findByRole('button', { name: 'Add a condition' }));
    expect(screen.getByRole('button', { name: 'Test live' })).toBeDisabled();
    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    expect(screen.getByRole('button', { name: 'Add a condition' })).toBeInTheDocument();
    await userEvent.click(screen.getByRole('tab', { name: 'Turn on' }));

    // Save goes to what is still to choose, in the step's own order.
    await next('Save changes');
    const unknown = screen.getByRole('combobox', { name: 'If the state is not known' });
    await waitFor(() => expect(unknown).toHaveFocus());
    await userEvent.selectOptions(unknown, 'else');
    await next('Save changes');
    const then = within(screen.getByRole('region', { name: 'Step 4: Then' }));
    const add = then.getByRole('button', { name: 'Add a command' });
    await waitFor(() => expect(add).toHaveFocus());
    await userEvent.click(add);
    await next('Save changes');
    const command = then.getByRole('combobox', { name: 'Command' });
    await waitFor(() => expect(command).toHaveFocus());
    await userEvent.selectOptions(command, 'Mute');
    expect(saves).toEqual([]);

    // The receiver has no state source: Review says so before the save.
    await next('Save changes');
    expect(
      await screen.findByText(/^Turn on, step 4: the Hub does not know the state of Receiver/),
    ).toBeInTheDocument();
    await next('Save changes');
    expect((saves[0]!.startSequence as unknown[])[3]).toEqual({
      type: 'If',
      when: { deviceId: '1', is: 'on', at: 'start' },
      on_unknown: 'else',
      then: [{ type: 'Command', deviceId: '1', command: 'Mute' }],
      else: [],
    });
  });

  it('goes to the condition it can only show as text when that names a deleted device', async () => {
    const groups = {
      all: [{ deviceId: '1', is: 'on' }, { not: { any: [{ deviceId: '77', is: 'on' }] } }],
    };
    const step = {
      type: 'If',
      when: groups,
      on_unknown: 'else',
      then: [{ type: 'Delay', delay: 100 }],
      else: [],
    };
    const { store, saves } = open({ id: '2' }, fakeHub([{ ...music, startSequence: [step] }]));
    store.snapshot = snapshotWith('step_conditions');
    await userEvent.type(await screen.findByDisplayValue('Music'), '!');
    await next('Save changes');
    await waitFor(() => expect(screen.getByText(/delete this step/)).toHaveFocus());
    expect(saves).toEqual([]);
  });

  it('adds no input beside one under a condition, and says where it is', async () => {
    const step = {
      type: 'If',
      when: { deviceId: '1', is: 'on', at: 'start' },
      on_unknown: 'else',
      then: [],
      else: [{ type: 'Command', deviceId: '1', command: 'InputCd' }],
    };
    const { store } = open({ id: '2' }, fakeHub([{ ...music, startSequence: [step] }]));
    store.snapshot = snapshotWith('step_conditions');
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Inputs' }));
    expect(await screen.findByRole('radio', { name: 'Only under a condition' })).toBeChecked();
    expect(screen.queryByText(/^We filled these in/)).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    expect(await screen.findByText('Receiver: Only under a condition')).toBeInTheDocument();
  });

  it('goes to the field a problem names, in a branch or after it', async () => {
    const steps = [
      {
        type: 'If',
        when: { deviceId: '3', is: 'on', assumed: true },
        on_unknown: 'else',
        then: [
          { type: 'Delay', delay: 100 },
          { type: 'Command', deviceId: '1', command: 'InputCd' },
        ],
        else: [],
      },
      { type: 'Command', deviceId: '1', command: 'InputCd' },
    ];
    const { store } = open({ id: '2' }, fakeHub([{ ...music, startSequence: steps }]));
    store.snapshot = snapshotWith('step_conditions');
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    const devices = await screen.findAllByRole('combobox', { name: 'Device' });
    // The condition's, that of step 1.2 and that of step 2; the last two lose their command.
    await userEvent.selectOptions(devices[2]!, '3');
    await next('Save changes');
    const commands = screen.getAllByRole('combobox', { name: 'Command' });
    await waitFor(() => expect(commands[1]).toHaveFocus());
    await userEvent.selectOptions(commands[1]!, 'Mute');
    await userEvent.selectOptions(devices[1]!, '3');
    await next('Save changes');
    await waitFor(() => expect(commands[0]).toHaveFocus());
  });

  it('offers when a step is done and what its failure does only on a Hub that has it', async () => {
    const { saves, store } = open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    const line = 'When it is done, and if it fails';
    expect(screen.queryByText(line)).toBeNull();

    store.snapshot = snapshotWith('fsm');
    await userEvent.click(await screen.findByText(line));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'If it fails' }), 'retry');
    await next('Save changes');

    expect(saves[0].startSequence).toEqual([
      { type: 'Command', deviceId: '1', command: 'InputCd', delay: 300, on_fail: 'retry' },
      { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
      { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
    ]);
  });

  it('names a stored wait that nothing ends in Review, on a Hub that has the rules', async () => {
    const wait = { type: 'Command', deviceId: '1', command: 'InputCd', complete: 'acked' };
    const { store } = open({ id: '2' }, fakeHub([{ ...music, startSequence: [wait] }]));
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    const problem = /^Turn on, step 1: nothing confirms InputCd/;
    expect(screen.queryByText(problem)).toBeNull();

    store.snapshot = snapshotWith('fsm');
    expect(await screen.findByText(problem)).toBeInTheDocument();
  });

  it('names a stored wait for a state the device cannot show in Review', async () => {
    const verify = { condition: 'on' };
    const wait = {
      type: 'Command',
      deviceId: '1',
      command: 'InputCd',
      complete: 'verified',
      verify,
    };
    const { store } = open({ id: '2' }, fakeHub([{ ...music, startSequence: [wait] }]));
    store.snapshot = snapshotWith('fsm');
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    expect(
      await screen.findByText(/^Turn on, step 1: the state of Receiver cannot show/),
    ).toBeInTheDocument();
  });

  it.each([
    { id: '2', tab: 'Turn on', condition: 'on' },
    { id: '2', tab: 'Turn off', condition: 'off' },
    { id: '-1', tab: 'When everything turns off', condition: 'off' },
    { id: '-1', tab: 'When leaving Power Off', condition: 'on' },
  ])('waits for $condition first in “$tab”', async ({ id, tab, condition }) => {
    const steps = [{ type: 'Command', deviceId: '5', command: 'PowerToggle' }];
    const sequences = { startSequence: steps, stopSequence: steps };
    const hub = fakeHub([
      { ...music, ...sequences },
      { ...music, id: '-1', name: 'PowerOff', ...sequences },
    ]);
    const get = hub.http.get.getMockImplementation()!;
    hub.http.get.mockImplementation(async (path) =>
      path === '/api/inventory'
        ? {
            devices: inventory.devices.map((device) => ({
              ...device,
              stateSource: 'probe' as const,
            })),
          }
        : get(path),
    );
    const { store } = open({ id }, hub);
    store.snapshot = snapshotWith('fsm');
    if (id === '2') {
      await screen.findByDisplayValue('Music');
      await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    }
    await userEvent.click(await screen.findByRole('tab', { name: tab }));
    await userEvent.click(screen.getByText('When it is done, and if it fails'));
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'The step is done' }),
      'verified',
    );
    expect(screen.getByRole('combobox', { name: 'Its state shows' })).toHaveValue(condition);
  });

  it('tests the turn-off steps live as edited, without saving them', async () => {
    const { http, saves, snackbar } = open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));

    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    const step = within(screen.getByRole('list', { name: 'Turn off' })).getByRole('listitem');
    await userEvent.click(within(step).getByRole('button', { name: 'More: Hold (seconds)' }));
    await userEvent.click(screen.getByRole('button', { name: 'Test live' }));

    expect(http.post).toHaveBeenCalledExactlyOnceWith(
      '/api/activity-test-sequence',
      {
        steps: [{ type: 'Command', deviceId: '1', command: 'InputCd', hold: 1300, extra: 'kept' }],
      },
      { timeoutMs: 12000 + 10000 + 1300 },
    );
    expect(snackbar.current?.message).toBe('The Hub ran the steps.');
    expect(saves).toEqual([]);
  });

  it('keeps the button off while a test runs, on both tabs and in an editor opened again', async () => {
    let answer: (value: unknown) => void = () => undefined;
    const hub = fakeHub([music], {
      testAnswer: () => new Promise((resolve) => (answer = resolve)),
    });
    const liveTest = new LiveTest(hub.http as unknown as HubHttpClient, new SnackbarService());
    const openSequences = async () => {
      await screen.findByDisplayValue('Music');
      await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    };
    const { unmount } = open({ id: '2' }, hub, { liveTest });
    await openSequences();

    await userEvent.click(screen.getByRole('button', { name: 'Test live' }));
    expect(screen.getByRole('button', { name: 'Testing…' })).toBeDisabled();
    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    expect(screen.getByRole('button', { name: 'Testing…' })).toBeDisabled();

    // Leaving the editor does not end the Hub's test: the next editor waits for it too.
    unmount();
    open({ id: '2' }, hub, { liveTest });
    await openSequences();
    expect(screen.getByRole('button', { name: 'Testing…' })).toBeDisabled();
    expect(hub.posts).toEqual(['/api/activity-test-sequence']);

    answer({ ok: true, executed: 1 });
    expect(await screen.findByRole('button', { name: 'Test live' })).toBeEnabled();
  });

  it('uses the app’s Test Live, which a test still running keeps off in an editor opened again', async () => {
    let answer: (value: unknown) => void = () => undefined;
    const send = vi
      .spyOn(appHubHttp, 'post')
      .mockImplementation(() => new Promise((done) => (answer = done)));
    const openSequences = async () => {
      await screen.findByDisplayValue('Music');
      await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    };
    const { unmount } = open({ id: '2' }, fakeHub([music]), { liveTest: 'app' });
    await openSequences();
    await userEvent.click(screen.getByRole('button', { name: 'Test live' }));
    unmount();

    open({ id: '2' }, fakeHub([music]), { liveTest: 'app' });
    await openSequences();
    expect(screen.getByRole('button', { name: 'Testing…' })).toBeDisabled();
    expect(send).toHaveBeenCalledOnce();

    answer({ ok: true, executed: 1 });
    expect(await screen.findByRole('button', { name: 'Test live' })).toBeEnabled();
    send.mockRestore();
  });

  it('tests each Power Off sequence live', async () => {
    const { http } = open({ id: '-1' });
    await screen.findByText('Step 1 of 2');
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(screen.getByRole('button', { name: 'Test live' }));

    expect(http.post).toHaveBeenCalledExactlyOnceWith(
      '/api/activity-test-sequence',
      { steps: [{ type: 'Delay', deviceId: '0', command: '', delay: 1000 }] },
      { timeoutMs: 12000 + 1000 },
    );

    await userEvent.click(screen.getByRole('tab', { name: 'When leaving Power Off' }));
    expect(screen.getByRole('button', { name: 'Test live' })).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(screen.getByRole('button', { name: 'Test live' }));

    expect(http.post).toHaveBeenLastCalledWith(
      '/api/activity-test-sequence',
      { steps: Array(2).fill({ type: 'Delay', deviceId: '0', command: '', delay: 1000 }) },
      { timeoutMs: 12000 + 2000 },
    );
  });

  it('offers no test for a sequence without steps', async () => {
    open({ id: '2' }, fakeHub([{ ...music, stopSequence: [] }]));
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));

    expect(screen.getByRole('button', { name: 'Test live' })).toBeEnabled();
    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    expect(screen.getByRole('button', { name: 'Test live' })).toBeDisabled();
  });

  it('says it waits for the Hub while a test without an answer may still run', async () => {
    open({ id: '2' }, fakeHub([music]), {
      liveTest: { running: true, waiting: true, run: vi.fn() },
    });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));

    expect(screen.getByRole('button', { name: 'Waiting for the Hub…' })).toBeDisabled();
  });

  it('offers no test while a step has no command, which the Hub would skip', async () => {
    open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));
    expect(
      screen.getByText('Sends these steps to the devices now, without saving them.'),
    ).toBeVisible();

    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    expect(screen.getByRole('button', { name: 'Test live' })).toBeDisabled();
    expect(
      screen.getByText(
        'Choose a command for every step to test them: the Hub skips a step without one.',
      ),
    ).toBeVisible();
  });

  it('will not save a step whose device was deleted', async () => {
    const broken = { ...music, startSequence: [{ type: 'Command', deviceId: '9', command: 'X' }] };
    const { saves } = open({ id: '2' }, fakeHub([broken]));
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));

    expect(
      await screen.findByText('Turn on, step 1: its device is no longer on the Hub (X).'),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save changes' })).toBeDisabled();
    expect(saves).toEqual([]);
  });

  it('opens a copy and the keys of the paired remote from its menu', async () => {
    const { router } = open({ id: '2' });
    const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
    await screen.findByDisplayValue('Music');

    await pick('Duplicate');
    await pick('Button map');

    expect(navigate.mock.calls.map(([path]) => path)).toEqual([
      '/activities/new/2',
      '/settings/remotes/1/buttons/2',
    ]);
  });

  it('has no Button map in its menu without a remote, and no menu for a copy or Power Off', async () => {
    const { rerender } = open({ id: '2' }, fakeHub([music]), { rfStatus: null });
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'More for Music' }));
    expect(screen.getAllByRole('menuitem').map((item) => item.textContent?.trim())).toEqual([
      'Duplicate',
      'Delete',
    ]);

    await rerender({ params: { from: '2' } });
    await screen.findByDisplayValue('Music (copy)');
    expect(screen.queryByRole('button', { name: /^More for/ })).toBeNull();
    await rerender({ params: { id: '-1' } });
    await screen.findByText('Step 1 of 2');
    expect(screen.queryByRole('button', { name: /^More for/ })).toBeNull();
  });

  it('deletes the activity once confirmed', async () => {
    const { posts, back } = open({ id: '2' });
    await screen.findByDisplayValue('Music');
    await pick('Delete');
    await userEvent.click(
      within(screen.getByRole('alertdialog', { name: 'Delete Music?' })).getByRole('button', {
        name: 'Delete',
      }),
    );

    expect(posts).toEqual(['/api/activity-delete']);
    expect(back).toHaveBeenCalledWith('/activities');
  });

  it('copies an activity under a new name, as a new one', async () => {
    const { saves } = open({ from: '2' });

    expect(await screen.findByDisplayValue('Music (copy)')).toBeInTheDocument();
    for (let i = 0; i < 5; i++) await next();
    await next('Save activity');

    expect(saves[0].id).toBeUndefined();
    expect(saves[0]).toMatchObject({ name: 'Music (copy)', order: 3, deviceIds: ['1'] });
  });

  it('edits both Power Off sequences on their own, each with what it does', async () => {
    const { saves } = open({ id: '-1' });

    expect(await screen.findByText('Step 1 of 2')).toBeInTheDocument();
    expect(screen.getByRole('tab', { name: 'When everything turns off' })).toHaveAttribute(
      'aria-selected',
      'true',
    );
    expect(screen.getByText(/each time everything turns off, after the Hub/)).toBeVisible();
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));

    await userEvent.click(screen.getByRole('tab', { name: 'When leaving Power Off' }));
    expect(screen.getByText(/once when you start any activity from Power Off/)).toBeVisible();
    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Device' }), 'TV');
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'PowerOn');
    await next('Next: Review');
    expect(
      screen.getByText('Steps: 1 when everything turns off, 1 when leaving Power Off'),
    ).toBeInTheDocument();
    await next('Save changes');

    expect(saves[0]).toMatchObject({
      id: '-1',
      name: 'PowerOff',
      startSequence: [{ type: 'Delay', delay: 1000 }],
      stopSequence: [{ type: 'Command', deviceId: '3', command: 'PowerOn' }],
    });
  });

  it('names the Power Off sequence a problem is in', async () => {
    const powerOff: Activity = {
      ...music,
      id: '-1',
      name: 'PowerOff',
      deviceIds: [],
      startSequence: [],
      stopSequence: [{ type: 'Command', deviceId: '3', command: '' }],
    };
    open({ id: '-1' }, fakeHub([powerOff]));
    await userEvent.click(await screen.findByRole('button', { name: 'Next: Review' }));

    expect(
      await screen.findByText('When leaving Power Off, step 1: choose a command.'),
    ).toBeInTheDocument();
  });

  it('says so when the activity is no longer on the Hub', async () => {
    open({ id: '42' });

    expect(await screen.findByText('This activity is no longer on the Hub.')).toBeInTheDocument();
  });

  it('does not close when the Hub stored fewer steps than it was sent', async () => {
    const { back } = open({ id: '2' }, fakeHub([music], { dropSteps: true }));
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await next('Save changes');

    expect(
      await screen.findByText(
        'The Hub did not save the activity: the Hub did not store it as it was sent',
      ),
    ).toBeInTheDocument();
    expect(back).not.toHaveBeenCalled();
  });

  it('opens the next address when the shell keeps the screen for another activity', async () => {
    const tv: Activity = { ...music, id: '4', name: 'Watch TV', startSequence: [] };
    const { rerender, saves } = open({ id: '2' }, fakeHub([music, tv]));
    const name = await screen.findByRole('textbox', { name: 'Name' });
    await userEvent.type(name, ' edited');

    // Another edit, then Duplicate: each opens its own activity, not the draft left behind.
    await rerender({ params: { id: '4' } });
    expect(await screen.findByDisplayValue('Watch TV')).toBeInTheDocument();
    await rerender({ params: { from: '2' } });
    expect(await screen.findByDisplayValue('Music (copy)')).toBeInTheDocument();
    expect(screen.getByText('Step 1 of 6')).toBeInTheDocument();
    for (let i = 0; i < 5; i++) await next();
    await next('Save activity');

    expect(saves[0]).toMatchObject({ name: 'Music (copy)', deviceIds: ['1'] });
    expect(saves[0].id).toBeUndefined();
  });

  const movie: Activity = { ...music, id: '4', name: 'Movie night', order: 3 };

  /**
   * Opens Music, renames it and saves or deletes it, with the Hub's answers held until `answer()`
   * (or `refuse()`) lets the oldest go. The Hub also has Movie night, for an address that changes
   * meanwhile.
   */
  async function held(action: 'save' | 'delete' = 'save') {
    const hub = fakeHub([music, movie]);
    const store = hub.http.post.getMockImplementation()!;
    const waiting: { answer: () => void; refuse: () => void }[] = [];
    hub.http.post.mockImplementation(
      (path, body) =>
        new Promise((done, fail) =>
          waiting.push({
            answer: () => done(store(path, body)),
            refuse: () => fail(new HubError('http', 'flash full')),
          }),
        ),
    );
    const opened = open({ id: '2' }, hub);
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    if (action === 'save') {
      await next('Save changes');
    } else {
      await pick('Delete');
      // The Hub has Music: the rename is not saved.
      const confirm = screen.getByRole('alertdialog', { name: 'Delete Music?' });
      await userEvent.click(within(confirm).getByRole('button', { name: 'Delete' }));
    }
    return {
      ...opened,
      /** The name the answer gives: the save's new one, or the one the Hub has for a delete. */
      named: action === 'save' ? 'Music room' : 'Music',
      answer: () => waiting.shift()!.answer(),
      refuse: () => waiting.shift()!.refuse(),
    };
  }

  it('says the delete failed when the Hub refuses it, on the editor the user is on', async () => {
    const { back } = open({ id: '2' }, fakeHub([music], { refuse: true }));
    // A rename not saved yet: the banner still names the activity the Hub has.
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await pick('Delete');
    const confirm = screen.getByRole('alertdialog', { name: 'Delete Music?' });
    await userEvent.click(within(confirm).getByRole('button', { name: 'Delete' }));

    expect(
      await screen.findByText('Could not delete Music: Activity file too large'),
    ).toBeInTheDocument();
    expect(screen.queryByText(/did not save/)).toBeNull();
    expect(back).not.toHaveBeenCalled();
  });

  it('names the activity as the Hub stored it when deleting it with an unsaved rename', async () => {
    const { snackbar } = open({ id: '2' });
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await pick('Delete');
    const confirm = screen.getByRole('alertdialog', { name: 'Delete Music?' });
    await userEvent.click(within(confirm).getByRole('button', { name: 'Delete' }));

    await vi.waitFor(() => expect(snackbar.current?.message).toBe('Music deleted'));
  });

  it('holds its changes until the Hub has saved them, so Push stays back meanwhile', async () => {
    const { router, back, answer } = await held();

    expect(router.pushHeld).toBe(true);
    answer();
    await vi.waitFor(() => expect(back).toHaveBeenCalled());
    expect(router.pushHeld).toBe(false);
  });

  for (const action of ['save', 'delete'] as const) {
    it(`goes where the user asked during the ${action}, once done, without asking to discard`, async () => {
      const { router, back, answer } = await held(action);
      const leave = vi.spyOn(router, 'confirmLeave');
      await router.navigate('/devices');
      expect(router.leavePending).toBe(true);

      answer();
      await vi.waitFor(() => expect(leave).toHaveBeenCalled());
      expect(router.leavePending).toBe(false);
      expect(back).not.toHaveBeenCalled();
    });

    it(`stays where the user went by Discard during the ${action}`, async () => {
      const { back, unmount, answer, snackbar } = await held(action);
      unmount();

      answer();
      // The snackbar says it is done just before the editor would leave.
      await vi.waitFor(() => expect(snackbar.current).not.toBeNull());
      expect(back).not.toHaveBeenCalled();
    });

    it(`leaves another activity's editor, opened during the ${action}, as it is`, async () => {
      const { back, rerender, answer, snackbar, named } = await held(action);
      await rerender({ params: { id: '4' } });
      expect(await screen.findByDisplayValue('Movie night')).toBeInTheDocument();
      // The new address is not waiting for that request.
      expect(screen.getByRole('button', { name: /^Next/ })).not.toHaveAttribute('aria-disabled');

      answer();
      await vi.waitFor(() => expect(snackbar.current?.message).toMatch(new RegExp(`^${named} `)));
      expect(back).not.toHaveBeenCalled();
      expect(screen.getByDisplayValue('Movie night')).toBeInTheDocument();
    });

    it(`says in a snackbar that the ${action} failed, once another activity is open`, async () => {
      const { rerender, refuse, snackbar, named } = await held(action);
      await rerender({ params: { id: '4' } });
      await screen.findByDisplayValue('Movie night');

      refuse();
      await vi.waitFor(() =>
        expect(snackbar.current?.message).toBe(`Could not ${action} ${named}: flash full`),
      );
      expect(snackbar.current?.duration).toBe(SNACKBAR_ACTION_DURATION);
      expect(screen.queryByRole('alert')).toBeNull();
    });

    it(`keeps the next activity's own save running when the ${action} answers`, async () => {
      const { rerender, refuse, snackbar } = await held(action);
      await rerender({ params: { id: '4' } });
      await userEvent.type(await screen.findByDisplayValue('Movie night'), ' in');
      await userEvent.click(screen.getByRole('button', { name: 'Review' }));
      await next('Save changes');

      refuse();
      await vi.waitFor(() => expect(snackbar.current).not.toBeNull());
      expect(screen.getByRole('button', { name: 'Save changes' })).toHaveAttribute(
        'aria-disabled',
        'true',
      );
    });
  }

  it('keeps the app snackbar above its bar of Back and Next', async () => {
    vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(72);
    open({ id: '2' });
    await screen.findByDisplayValue('Music');
    vi.restoreAllMocks();

    expect(appSnackbar().clearance).toBe(72);
  });

  it('still asks before leaving changes made after a save', async () => {
    const { router, back } = open({ id: '2' });
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await next('Save changes');
    await vi.waitFor(() => expect(back).toHaveBeenCalled());

    await userEvent.type(screen.getByRole('textbox', { name: 'Name' }), ' two');
    await router.navigate('/remote');

    expect(router.leavePending).toBe(true);
  });

  it('waits for the devices when they cannot be read, instead of calling them deleted', async () => {
    const hub = fakeHub([music]);
    const answer = hub.http.get.getMockImplementation()!;
    hub.http.get.mockImplementation(async (path: string) => {
      if (path === '/api/inventory') throw new HubError('network', 'Cannot reach the Hub');
      return answer(path);
    });
    open({ id: '2' }, hub);
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));

    expect(
      await screen.findByText(
        'The devices could not be read from the Hub: the checks that need them wait.',
      ),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save changes' })).toBeEnabled();

    hub.http.get.mockImplementation(answer);
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    await vi.waitFor(() => expect(screen.queryByText(/The devices could not be read/)).toBeNull());
  });

  it('shows a step with no device as such, not as the first device', async () => {
    const blank = { ...music, startSequence: [{ type: 'Command', deviceId: '', command: 'Home' }] };
    open({ id: '2' }, fakeHub([blank]));
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Steps' }));

    const step = within(screen.getByRole('list', { name: 'Turn on' })).getByRole('listitem');
    const device = within(step).getByRole('combobox', { name: 'Device' });
    expect(device).toHaveValue('');
    expect(within(device).getByRole('option', { selected: true })).toHaveTextContent(
      'Choose a device',
    );
  });
});

describe('ActivityEditorScreen, Save on every step of an existing activity', () => {
  const save = () => screen.getByRole('button', { name: 'Save changes' });
  const openStep = async (name: string) => {
    await screen.findByRole('navigation', { name: 'Editor steps' });
    await userEvent.click(screen.getByRole('button', { name }));
  };

  it('saves from the step the change was made on, and closes', async () => {
    const { saves, back, snackbar } = open({ id: '2' });
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(save());

    expect(saves).toHaveLength(1);
    expect(saves[0]).toMatchObject({ id: '2', name: 'Music room', deviceIds: ['1'] });
    expect(snackbar.current?.message).toBe('Music room saved');
    expect(back).toHaveBeenCalledWith('/activities');
  });

  it('is the main action of each step, off until something changed', async () => {
    open({ id: '2' });
    await screen.findByDisplayValue('Music');

    for (const step of ['Name and icon', 'Devices and roles', 'Inputs', 'Buttons', 'Steps']) {
      await openStep(step);
      expect(save()).toBeDisabled();
      expect(save()).toHaveAttribute('data-variant', 'filled');
      expect(screen.getByRole('button', { name: /^Next: / })).toHaveAttribute(
        'data-variant',
        'outlined',
      );
    }
    await openStep('Review');
    expect(screen.getByRole('button', { name: 'Save changes' })).toBeDisabled();

    await openStep('Name and icon');
    await userEvent.type(screen.getByDisplayValue('Music'), ' room');
    expect(save()).toBeEnabled();
    // The Hub stores the name trimmed: back to the same one, nothing is left to save.
    await userEvent.clear(screen.getByRole('textbox', { name: 'Name' }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Name' }), 'Music ');
    expect(save()).toBeDisabled();
  });

  it('is not offered before the last step of a new activity, nor of a copy', async () => {
    const { rerender } = open({});
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), 'Play');
    expect(screen.queryByRole('button', { name: 'Save changes' })).toBeNull();

    await rerender({ params: { from: '2' } });
    await screen.findByDisplayValue('Music (copy)');
    expect(screen.queryByRole('button', { name: 'Save changes' })).toBeNull();
  });

  it('writes the keys picked on the Buttons step', async () => {
    const { saves, mapSaves } = open({ id: '2' });
    await openStep('Buttons');
    await userEvent.selectOptions(await screen.findByRole('combobox', { name: 'Volume' }), '1');
    await userEvent.click(save());

    expect(saves).toHaveLength(1);
    expect(mapSaves.map(({ slot }) => slot)).toEqual([1, 2]);
  });

  it('opens the step and the tab of a problem, says it, and saves once it is solved', async () => {
    const { saves } = open({ id: '2' });
    await openStep('Steps');
    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    const problem = 'Turn off, step 2: choose a command.';
    expect(screen.queryByText(problem)).toBeNull();

    await openStep('Name and icon');
    await userEvent.click(save());

    expect(await screen.findByText(problem)).toHaveAttribute('role', 'alert');
    expect(screen.getByText('Step 5 of 6')).toBeInTheDocument();
    expect(screen.getByRole('tab', { name: 'Turn off' })).toHaveAttribute('aria-selected', 'true');
    expect(saves).toEqual([]);

    const added = within(screen.getByRole('list', { name: 'Turn off' })).getAllByRole(
      'listitem',
    )[1]!;
    const command = within(added).getByRole('combobox', { name: 'Command' });
    expect(command).toHaveFocus();
    await userEvent.selectOptions(command, 'Mute');
    expect(screen.queryByText(problem)).toBeNull();
    await userEvent.click(save());
    expect(saves).toHaveLength(1);
  });

  it('opens the name step when the name is missing', async () => {
    const { saves } = open({ id: '2' });
    await userEvent.clear(await screen.findByDisplayValue('Music'));
    await openStep('Inputs');
    await userEvent.click(save());

    expect(await screen.findByText('The activity has no name.')).toBeInTheDocument();
    expect(screen.getByRole('textbox', { name: 'Name' })).toBeInvalid();
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveFocus();
    expect(saves).toEqual([]);
  });

  it('moves to the device of a step whose device was deleted', async () => {
    const deleted = { type: 'Command', deviceId: '9', command: 'X' };
    const { saves } = open({ id: '2' }, fakeHub([{ ...music, startSequence: [deleted] }]));
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(save());

    expect(await screen.findByRole('combobox', { name: 'Device' })).toHaveFocus();
    expect(saves).toEqual([]);
  });

  it('shows Review first when the change brought a warning, and saves from there', async () => {
    const { saves } = open({ id: '2' });
    await openStep('Devices and roles');
    await userEvent.click(screen.getByRole('button', { name: 'Remove Receiver' }));
    await userEvent.click(save());

    expect(screen.getByText('Step 6 of 6')).toBeInTheDocument();
    expect(
      await screen.findByText(/^Turn off, step 1: Receiver is not one of the activity/),
    ).toBeInTheDocument();
    expect(saves).toEqual([]);
    await next('Save changes');
    expect(saves[0]).toMatchObject({ deviceIds: [] });
  });

  it('stays on Review for a double click on Save that brought a warning', async () => {
    const { saves } = open({ id: '2' });
    await openStep('Devices and roles');
    await userEvent.click(screen.getByRole('button', { name: 'Remove Receiver' }));
    await userEvent.dblClick(save());

    expect(screen.getByText('Step 6 of 6')).toBeInTheDocument();
    expect(saves).toEqual([]);
  });

  it('says in the bar, beside Save, that the activities changed elsewhere', async () => {
    const { store } = open({ id: '2' });
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    store.push('activities');

    const notice = await screen.findByText(
      'The activities changed on the Hub while you were editing.',
    );
    expect(save().closest('.bar')).toContainElement(notice);
  });

  it('says that a Power Off entry has no name, which no step can give', async () => {
    const { saves } = open({ id: '-1' }, fakeHub([{ ...music, id: '-1', name: '' }]));
    await screen.findByText('Step 1 of 2');
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(save());

    expect(await screen.findByText('The activity has no name.')).toBeInTheDocument();
    expect(screen.getByText('Step 1 of 2')).toBeInTheDocument();
    expect(saves).toEqual([]);
  });

  // A banner's text comes a frame after its alert: only the alert tells at once that none is shown.
  const alert = () => screen.queryByRole('alert');

  it('drops an old refusal when Save opens a new warning', async () => {
    open({ id: '2' }, fakeHub([music], { refuse: true }));
    await openStep('Devices and roles');
    await userEvent.click(screen.getByRole('button', { name: 'Add TV' }));
    await userEvent.click(save());
    await waitFor(() => expect(alert()).toBeInTheDocument());

    await userEvent.click(screen.getByRole('button', { name: 'Remove Receiver' }));
    await userEvent.click(save());
    expect(screen.getByText('Step 6 of 6')).toBeInTheDocument();
    expect(alert()).toBeNull();
  });

  it('drops an old refusal when Save opens a problem, which is then solved', async () => {
    open({ id: '2' }, fakeHub([music], { refuse: true }));
    await openStep('Steps');
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(save());
    await waitFor(() => expect(alert()).toBeInTheDocument());

    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    await userEvent.click(save());
    expect(await screen.findByText(/choose a command\.$/)).toHaveAttribute('role', 'alert');
    await userEvent.click(screen.getAllByRole('button', { name: /^Delete step/ }).at(-1)!);
    expect(alert()).toBeNull();
  });

  it('says a problem on its own step only, until another step is opened', async () => {
    open({ id: '2' });
    await openStep('Steps');
    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    await openStep('Name and icon');
    await userEvent.clear(screen.getByRole('textbox', { name: 'Name' }));
    await next('Next: Devices and roles');
    expect(await screen.findByText('The activity has no name.')).toBeInTheDocument();
    await userEvent.type(screen.getByRole('textbox', { name: 'Name' }), 'M');
    expect(alert()).toBeNull();

    await userEvent.click(save());
    expect(await screen.findByText(/choose a command\.$/)).toBe(alert());
    await openStep('Inputs');
    await openStep('Steps');
    expect(alert()).toBeNull();
  });

  it('opens the Steps step on its first tab, after another step or activity', async () => {
    const { rerender } = open({ id: '2' }, fakeHub([music, { ...music, id: '4', name: 'Movie' }]));
    const turnOn = () => screen.getByRole('tab', { name: 'Turn on' });
    const openTurnOff = async () => {
      await openStep('Steps');
      await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
      expect(turnOn()).toHaveAttribute('aria-selected', 'false');
    };

    await openTurnOff();
    await openStep('Inputs');
    await openStep('Steps');
    expect(turnOn()).toHaveAttribute('aria-selected', 'true');

    // Power Off opens on its Steps step: nothing but the new address resets the tab.
    await openTurnOff();
    await rerender({ params: { id: '-1' } });
    await screen.findByText('Step 1 of 2');
    expect(screen.getAllByRole('tab')[0]).toHaveAttribute('aria-selected', 'true');
  });

  it('saves at once with a warning the activity already had', async () => {
    const outside = { ...music, deviceIds: [] };
    const { saves } = open({ id: '2' }, fakeHub([outside]));
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(save());

    expect(saves).toHaveLength(1);
  });

  it('saves the Power Off steps from their own step', async () => {
    const { saves } = open({ id: '-1' });
    await screen.findByText('Step 1 of 2');
    expect(save()).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(save());

    expect(saves[0]).toMatchObject({ id: '-1', startSequence: [{ type: 'Delay', delay: 1000 }] });
  });

  it('sends one save for a double click, and takes no edit meanwhile', async () => {
    const hub = fakeHub([music]);
    const { saves, back } = open({ id: '2' }, hub);
    const name = await screen.findByDisplayValue('Music');
    await userEvent.type(name, ' room');
    const release = holdNextCall(hub.http.post);
    await userEvent.dblClick(save());

    expect(save()).toHaveAttribute('aria-busy', 'true');
    expect(screen.getByRole('button', { name: /^Next/ })).toBeDisabled();
    expect(name).toBeDisabled();
    release();
    await vi.waitFor(() => expect(back).toHaveBeenCalledOnce());
    expect(saves).toHaveLength(1);
  });

  it('keeps the step and its changes when the Hub refuses the save, and says why', async () => {
    const { back } = open({ id: '2' }, fakeHub([music], { refuse: true }));
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(save());

    expect(
      await screen.findByText('The Hub did not save the activity: Activity file too large'),
    ).toBeInTheDocument();
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Music room');
    expect(save()).toBeEnabled();
    expect(back).not.toHaveBeenCalled();
  });
});

describe('ActivityEditorScreen, the Buttons step of an existing activity', () => {
  const amp = (command: string) => ({ deviceId: '1', command });
  /** Slot 1 sends the volume to the receiver, slot 2 to the TV, with a long press kept. */
  const maps = (): Record<number, RemoteSlotMap> => ({
    1: { activities: { '2': { VolumeUp: amp('VolumeUp'), Guide: amp('InputCd') } } },
    2: {
      activities: {
        '2': { VolumeUp: { deviceId: '3', command: 'Mute', longPress: amp('Mute') } },
      },
    },
  });
  const toButtons = async () => {
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Buttons' }));
  };

  it('says what each set of keys does now on each remote, and changes nothing by itself', async () => {
    const { mapSaves, saves } = open({ id: '2' }, fakeHub([music], { maps: maps() }));
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(screen.getByRole('button', { name: 'Buttons' }));

    expect(screen.getByRole('combobox', { name: 'Volume' })).toHaveValue('');
    expect(
      await screen.findByText(
        'Now: Receiver on Slot 1 · Harmony Ultimate; TV on Slot 2 · Harmony Companion',
      ),
    ).toBeInTheDocument();
    expect(screen.getAllByText('Now: not set').length).toBeGreaterThan(0);
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    expect(screen.getByText('The remotes’ keys stay as they are')).toBeInTheDocument();
    await next('Save changes');

    expect(saves).toHaveLength(1);
    expect(mapSaves).toEqual([]);
  });

  it('writes a picked set of keys over the stored ones, keeping the others and the long press', async () => {
    const { mapSaves } = open({ id: '2' }, fakeHub([music], { maps: maps() }));
    await toButtons();
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    const volume = { type: 'command', action: 'device_cmd', deviceId: '1' };
    expect(mapSaves.map(({ slot, map }) => ({ slot, keys: map.activities['2'] }))).toEqual([
      {
        slot: 1,
        keys: {
          // Already the receiver's VolumeUp: left as it was stored.
          VolumeUp: amp('VolumeUp'),
          Guide: amp('InputCd'),
          VolumeDown: { ...volume, command: 'VolumeDown' },
          VolumeMute: { ...volume, command: 'Mute' },
        },
      },
      {
        slot: 2,
        keys: {
          VolumeUp: { ...volume, command: 'VolumeUp', longPress: amp('Mute') },
          VolumeDown: { ...volume, command: 'VolumeDown' },
          VolumeMute: { ...volume, command: 'Mute' },
        },
      },
    ]);
  });

  it('closes once the activity is saved, and names the remote that refused its keys', async () => {
    const { saves, mapSaves, back, snackbar } = open(
      { id: '2' },
      fakeHub([music], { maps: maps(), refuseMaps: [2] }),
    );
    await toButtons();
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    expect(saves).toHaveLength(1);
    expect(mapSaves.map(({ slot }) => slot)).toEqual([1]);
    expect(snackbar.current?.message).toBe(
      'Music saved, but not all its keys: Slot 2 · Harmony Companion: Mapping too large',
    );
    expect(back).toHaveBeenCalledWith('/activities');
  });

  it('says so when a remote’s keys cannot be read, and still writes the others', async () => {
    const hub = fakeHub([music], { maps: maps() });
    const read = hub.http.get.getMockImplementation()!;
    hub.http.get.mockImplementation(async (path: string) => {
      if (path === '/api/rf-mapping?slot=2') throw new HubError('network', 'Cannot reach the Hub');
      return read(path);
    });
    const { mapSaves, snackbar } = open({ id: '2' }, hub);
    await toButtons();

    expect(
      await screen.findByText(
        'The keys of Slot 2 · Harmony Companion could not be read: Cannot reach the Hub',
      ),
    ).toBeInTheDocument();
    // The volume and the Guide key of slot 1 both go to the receiver.
    expect(await screen.findAllByText('Now: Receiver')).toHaveLength(2);
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');

    expect(mapSaves.map(({ slot }) => slot)).toEqual([1]);
    expect(snackbar.current?.message).toBe(
      'Music saved, but not all its keys: Slot 2 · Harmony Companion: Cannot reach the Hub',
    );
  });

  it('sets no keys without a paired remote', async () => {
    const { mapSaves } = open({}, fakeHub([music]), { rfStatus: rfStatusStoppedFixture });
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), 'Play');
    await next();
    await userEvent.click(screen.getByRole('button', { name: 'Add Receiver' }));
    await next();
    await next('Next: Buttons');

    expect(screen.getByText(/^No Harmony remote is paired\./)).toBeInTheDocument();
    expect(screen.queryByRole('combobox', { name: 'Volume' })).toBeNull();
    await next('Next: Steps');
    await next('Next: Review');
    // Nothing is proposed for remotes that are not there.
    expect(screen.getByText('No Harmony remote is paired')).toBeInTheDocument();
    await next('Save activity');
    expect(mapSaves).toEqual([]);
  });

  it('offers a device for a role only when it has a command for one of its keys', async () => {
    open({ id: '2' }, fakeHub([music], { maps: maps() }));
    await screen.findByDisplayValue('Music');
    await userEvent.click(screen.getByRole('button', { name: 'Devices and roles' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add Lamp' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add TV' }));
    await userEvent.click(screen.getByRole('button', { name: 'Buttons' }));

    const names = (role: string) =>
      within(screen.getByRole('combobox', { name: role }))
        .getAllByRole('option')
        .map((option) => option.textContent);
    expect(names('Volume')).toEqual(['Keep as it is', 'Receiver · 3 keys', 'TV · 1 key']);
    expect(names('Channels')).toEqual(['Keep as it is', 'TV · 2 keys']);
  });

  it('shows in Review only the roles of devices the activity still has', async () => {
    open({ id: '2' }, fakeHub([music], { maps: maps() }));
    await toButtons();
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');
    await userEvent.click(screen.getByRole('button', { name: 'Devices and roles' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add TV' }));
    await userEvent.click(screen.getByRole('button', { name: 'Remove Receiver' }));
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));

    expect(screen.queryByText(/Volume: Receiver/)).toBeNull();
    expect(screen.getByText('The remotes’ keys stay as they are')).toBeInTheDocument();
  });

  it('asks before leaving with only a role picked', async () => {
    const { router } = open({ id: '2' }, fakeHub([music], { maps: maps() }));
    await toButtons();
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');

    await router.navigate('/devices');
    expect(router.leavePending).toBe(true);
  });

  /** Music and Movie night, Music's save held until `answer()`; the maps' saves go through. */
  function heldSave() {
    const movie: Activity = { ...music, id: '4', name: 'Movie night', order: 3 };
    const hub = fakeHub([music, movie], { maps: maps() });
    const store = hub.http.post.getMockImplementation()!;
    let answer: () => void = () => undefined;
    hub.http.post.mockImplementation((path, body) =>
      path.startsWith('/api/rf-mapping')
        ? store(path, body)
        : new Promise((done) => (answer = () => done(store(path, body)))),
    );
    return { ...open({ id: '2' }, hub), answer: () => answer() };
  }

  it('writes the keys picked when the save started, once another activity is open', async () => {
    const { rerender, answer, mapSaves, snackbar } = heldSave();
    await toButtons();
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');
    await rerender({ params: { id: '4' } });
    await screen.findByDisplayValue('Movie night');

    answer();
    await vi.waitFor(() => expect(snackbar.current?.message).toBe('Music saved'));
    expect(mapSaves.map(({ slot, map }) => [slot, Object.keys(map.activities)])).toEqual([
      [1, ['2']],
      [2, ['2']],
    ]);
    expect(mapSaves[1]!.map.activities['2']!['VolumeDown']).toMatchObject({ deviceId: '1' });
  });

  it('leaves the keys picked in another activity, opened during a save without keys', async () => {
    const { rerender, answer, mapSaves, snackbar } = heldSave();
    await userEvent.type(await screen.findByDisplayValue('Music'), ' room');
    await userEvent.click(screen.getByRole('button', { name: 'Review' }));
    await next('Save changes');
    await rerender({ params: { id: '4' } });
    await screen.findByDisplayValue('Movie night');
    await userEvent.click(screen.getByRole('button', { name: 'Buttons' }));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Volume' }), '1');

    answer();
    await vi.waitFor(() => expect(snackbar.current?.message).toBe('Music room saved'));
    expect(mapSaves).toEqual([]);
    expect(screen.getByRole('combobox', { name: 'Volume' })).toHaveValue('1');
  });

  it('reads the paired remotes itself before the Hub’s events give them', async () => {
    const hub = fakeHub([music], { maps: maps() });
    open({ id: '2' }, hub, { rfStatus: null });
    await toButtons();

    expect(await screen.findByRole('combobox', { name: 'Volume' })).toBeInTheDocument();
    expect(hub.http.get).toHaveBeenCalledWith('/api/rf/status');
  });

  describe('a change made on the Hub (UI_INVENTORY 19.04)', () => {
    const activityReads = (http: { get: { mock: { calls: unknown[][] } } }) =>
      http.get.mock.calls.filter(([path]) => path === '/api/activities').length;

    it('shows the activity as changed at once while nothing was changed here', async () => {
      const hub = fakeHub([music]);
      const { store } = open({ id: '2' }, hub);
      const name = await screen.findByRole('textbox', { name: 'Name' });

      await hub.http.post('/api/activity-save', {
        ...music,
        name: 'Records',
        startSequence: [],
        stopSequence: [],
      });
      store.push('activities');

      await waitFor(() => expect(name).toHaveValue('Records'));
      expect(screen.queryByText(/changed on the Hub/)).toBeNull();
    });

    it('keeps the name typed while the change is read, with its focus', async () => {
      const hub = fakeHub([music]);
      const { store } = open({ id: '2' }, hub);
      const name = await screen.findByRole('textbox', { name: 'Name' });
      const release = holdNextCall(hub.http.get);

      store.push('activities');
      await userEvent.type(name, ' room');
      release();
      await hub.http.get.mock.results.at(-1)!.value;
      await tick();

      expect(name).toHaveValue('Music room');
      expect(name).toHaveFocus();
      expect(
        await screen.findByText('The activities changed on the Hub while you were editing.'),
      ).toBeInTheDocument();
    });

    it('keeps the name typed and says so when the change read meanwhile fails', async () => {
      const hub = fakeHub([music]);
      const { store } = open({ id: '2' }, hub);
      const name = await screen.findByRole('textbox', { name: 'Name' });
      const release = holdNextCall(hub.http.get, new Error('Hub unreachable'));

      store.push('activities');
      await userEvent.type(name, ' room');
      release();
      await hub.http.get.mock.results.at(-1)!.value.catch(() => undefined);
      await tick();

      expect(name).toHaveValue('Music room');
      expect(
        await screen.findByText('The activities changed on the Hub while you were editing.'),
      ).toBeInTheDocument();
    });

    it('reads nothing more once the editor is left with a change waiting', async () => {
      const hub = fakeHub([music]);
      const { store, unmount } = open({ id: '2' }, hub);
      await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), ' room');
      store.push('activities');
      const reads = activityReads(hub.http);

      unmount();
      store.push('activities');
      await tick();

      expect(activityReads(hub.http)).toBe(reads);
    });
  });
});
