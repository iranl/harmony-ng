import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { SnackbarService } from '../../lib/components/snackbar.svelte.js';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { ActivityControl } from '../../lib/services/activity-control.svelte';
import { HubStore, type HubStoreHttp } from '../../lib/services/hub.svelte';
import { InventoryStore } from '../../lib/services/inventory.svelte';
import type {
  ActivitiesResponse,
  ActivityStateEvent,
  Inventory,
  RfStatusEvent,
  UserRole,
} from '../../lib/services/types';
import { FakeWebSocket } from '../../test/fixtures/fakeWebSocket';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { activityIconPaths } from '../../lib/icons/item-icons';
import ActivitiesScreen from './ActivitiesScreen.svelte';

const inventory: Inventory = {
  devices: [
    { id: '1', name: 'Receiver', type: 'IR', commands: [] },
    { id: '3', name: 'TV', type: 'Television', commands: [] },
  ],
};

function list(currentId = '-1', state: 0 | 2 = 0): ActivitiesResponse {
  return {
    currentId,
    state,
    activities: [
      {
        id: '1',
        name: 'Watch TV',
        icon: 'watchtv.png',
        order: 1,
        type: 'Custom',
        deviceIds: ['3', '1'],
        startSequence: [{ type: 'Command', deviceId: '3', command: 'InputHdmi1' }],
        stopSequence: [],
      },
      {
        id: '2',
        name: 'Music',
        icon: 'music.png',
        order: 2,
        deviceIds: ['1'],
        // An activity of an older generation, its steps stored as text (6.14).
        startSequence: 'IRCommand|1|InputCd\nDelay|500',
        stopSequence: 'IRCommand|1|PowerOff',
      },
      {
        id: '-1',
        name: 'PowerOff',
        order: 0,
        deviceIds: [],
        startSequence: [{ type: 'Delay', delay: 200 }],
        stopSequence: [],
      },
    ],
  };
}

interface Options {
  role?: UserRole | null;
  activities?: ActivitiesResponse;
  running?: ActivityStateEvent | null;
  fail?: boolean;
  /** A real store: the screen then goes through a real activity control, as in the app. */
  hub?: HubStore;
  rfStatus?: RfStatusEvent | null;
}

function renderScreen(options: Options = {}) {
  const posts: Array<{ path: string; body: unknown }> = [];
  const http = {
    get: vi.fn(async (path: string) => {
      if (options.fail) throw new HubError('network', 'Cannot reach the Hub');
      return path === '/api/inventory' ? inventory : (options.activities ?? list());
    }),
    post: vi.fn(async (path: string, body: unknown) => {
      posts.push({ path, body });
      return { ok: true };
    }),
  };
  const router = createRouter();
  const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
  const snackbar = new SnackbarService();
  const control = { startActivity: vi.fn(async () => {}), powerOff: vi.fn(async () => {}) };
  const hub = options.hub ?? {
    activityState: options.running ?? null,
    configChanged: null,
    configRevisions: {},
    staleFiles: [],
    markFresh: vi.fn(),
    expectTransition: vi.fn(),
    rfStatus: options.rfStatus ?? null,
  };
  render(ActivitiesScreen, {
    context: routerContext(router),
    props: {
      http: http as unknown as HubHttpClient,
      snackbar,
      session: { role: options.role ?? 'admin' },
      hub,
      inventory: new InventoryStore({ ...http, baseUrl: '' } as unknown as HubHttpClient, hub),
      control: options.hub
        ? new ActivityControl(options.hub, http as unknown as HubHttpClient)
        : control,
    },
  });
  return { http, posts, navigate, snackbar, control };
}

const rows = () => within(screen.getByRole('list', { name: 'All activities' }));
const running: ActivityStateEvent = {
  type: 'activity_state',
  activity: '1',
  state: 2,
  busy: false,
  sending: false,
  queued: '2',
};

const stores: HubStore[] = [];

afterEach(() => {
  document.body.innerHTML = '';
  for (const store of stores.splice(0)) store.dispose();
  FakeWebSocket.reset();
});

/** A real store whose socket is down while REST answers: the fallback reads `GET /api/activity`. */
function socketDownStore(fetchState: () => Promise<unknown>): HubStore {
  FakeWebSocket.reset();
  const http = { baseUrl: '', checkHealth: async () => true, get: fetchState };
  const store = new HubStore({
    http: http as unknown as HubStoreHttp,
    webSocketUrl: 'ws://hub.example:8089/ws',
    socketFactory: (url) => new FakeWebSocket(url),
    visibility: null,
    pollIntervalMs: 10,
    reconnect: { initialDelayMs: 60000, maxDelayMs: 60000, factor: 2, jitter: 0 },
  });
  stores.push(store);
  store.start();
  FakeWebSocket.instances[0].fail();
  return store;
}

describe('ActivitiesScreen', () => {
  it('lists each activity with its devices and step counts, old text steps included', async () => {
    renderScreen();

    expect(await screen.findByRole('button', { name: 'Start Watch TV' })).toBeInTheDocument();
    expect(rows().getAllByRole('listitem')).toHaveLength(2);
    expect(rows().getByText('TV, Receiver · Steps: 1 on, 0 off')).toBeInTheDocument();
    expect(rows().getByText('Receiver · Steps: 2 on, 1 off')).toBeInTheDocument();
    // Each row draws its activity's own icon.
    const drawn = rows()
      .getAllByRole('listitem')
      .map((row) => row.querySelector('path')?.getAttribute('d'));
    expect(drawn).toEqual(
      [
        { name: 'Watch TV', icon: 'watchtv.png' },
        { name: 'Music', icon: 'music.png' },
      ].map((activity) => activityIconPaths(activity)[0]),
    );
    expect(screen.getByRole('heading', { name: 'Everything’s off' })).toBeInTheDocument();
    // Power Off is its own entry, with the steps it runs, not one of the activities.
    expect(
      screen.getByText('Steps: 1 when everything turns off, 0 when leaving Power Off'),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Turn everything off' })).toBeDisabled();
  });

  it('shows the running activity, what comes next, and turns it off at once', async () => {
    const { control } = renderScreen({ running });

    const card = await screen.findByRole('region', { name: 'Watch TV' });
    expect(within(card).getByText('Running now')).toBeInTheDocument();
    expect(within(card).getByText('TV, Receiver')).toBeInTheDocument();
    expect(within(card).getByText('Next: Music')).toBeInTheDocument();
    expect(rows().getByText(/^Running · TV, Receiver/)).toBeInTheDocument();

    await userEvent.click(within(card).getByRole('button', { name: 'Turn off' }));
    expect(control.powerOff).toHaveBeenCalledOnce();
  });

  it.each([
    ['Starting…', 1, true],
    ['Turning off…', 3, false],
  ] as const)(
    'heads the card %s during a switch, with Turn off only while it is not stopping',
    async (overline, state, canTurnOff) => {
      renderScreen({ running: { ...running, state } });

      const card = await screen.findByRole('region', { name: 'Watch TV' });
      expect(within(card).getByText(overline)).toBeInTheDocument();
      expect(within(card).queryByText('Running now')).toBeNull();
      expect(within(card).getByRole('button', { name: 'Turn off' })).toHaveProperty(
        'disabled',
        !canTurnOff,
      );
    },
  );

  it('opens the remote from the running activity', async () => {
    const { navigate } = renderScreen({ running });

    await userEvent.click(await screen.findByRole('button', { name: 'Open Remote' }));
    expect(navigate).toHaveBeenCalledWith('/remote');
  });

  it('turns off the running activity from its own row and from Power Off', async () => {
    const { control, posts } = renderScreen({ activities: list('1', 2) });

    await userEvent.click(await screen.findByRole('button', { name: 'Turn off Watch TV' }));
    await userEvent.click(screen.getByRole('button', { name: 'Turn everything off' }));
    expect(control.powerOff).toHaveBeenCalledTimes(2);
    expect(posts).toEqual([]);
  });

  it('starts an activity through the activity control, which reports a refusal', async () => {
    const { control, posts, snackbar } = renderScreen();

    await userEvent.click(await screen.findByRole('button', { name: 'Start Music' }));
    expect(control.startActivity).toHaveBeenCalledExactlyOnceWith('2');
    // The activity banner follows the start and says why the Hub refused it: not this screen.
    expect(posts).toEqual([]);
    expect(snackbar.current).toBeNull();
  });

  it('follows a start the Hub took while the socket is down', async () => {
    const states = [1, 2] as const;
    const fetchState = vi.fn(async () => ({
      activity: '1',
      state: states[Math.min(fetchState.mock.calls.length - 1, 1)],
      busy: false,
      sending: false,
      queued: null,
    }));
    renderScreen({ hub: socketDownStore(fetchState) });

    expect(await screen.findByRole('heading', { name: 'Everything’s off' })).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Start Watch TV' }));

    const card = await screen.findByRole('region', { name: 'Watch TV' });
    await vi.waitFor(() => expect(within(card).getByText('Running now')).toBeInTheDocument());
    expect(fetchState).toHaveBeenCalledWith('/api/activity', { timeoutMs: 3000 });
  });

  it('follows a power off the Hub took while the socket is down', async () => {
    const answers = [
      { activity: '1', state: 3 },
      { activity: '-1', state: 0 },
    ] as const;
    const fetchState = vi.fn(async () => ({
      ...answers[Math.min(fetchState.mock.calls.length - 1, 1)],
      busy: false,
      sending: false,
      queued: null,
    }));
    renderScreen({ activities: list('1', 2), hub: socketDownStore(fetchState) });

    const card = await screen.findByRole('region', { name: 'Watch TV' });
    await userEvent.click(within(card).getByRole('button', { name: 'Turn off' }));

    expect(
      await screen.findByRole('heading', { name: 'Everything’s off' }, { timeout: 2000 }),
    ).toBeInTheDocument();
    expect(fetchState).toHaveBeenCalledWith('/api/activity', { timeoutMs: 3000 });
  });

  it('opens the editor, a copy and the Power Off steps', async () => {
    const { navigate } = renderScreen();

    await userEvent.click(await screen.findByRole('button', { name: 'New activity' }));
    await userEvent.click(screen.getByRole('button', { name: 'More for Watch TV' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Edit' }));
    await userEvent.click(screen.getByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Duplicate' }));
    await userEvent.click(screen.getByRole('button', { name: 'More for Power Off' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Edit the power-off steps' }));

    expect(navigate.mock.calls.map(([path]) => path)).toEqual([
      '/activities/new',
      '/activities/1/edit',
      '/activities/new/2',
      '/activities/-1/edit',
    ]);
  });

  it('moves an activity down by saving the whole activity with its new order', async () => {
    const { posts, http } = renderScreen();

    await userEvent.click(await screen.findByRole('button', { name: 'More for Watch TV' }));
    expect(screen.getByRole('menuitem', { name: 'Move up' })).toBeDisabled();
    await userEvent.click(screen.getByRole('menuitem', { name: 'Move down' }));

    expect(posts).toEqual([
      {
        path: '/api/activity-save',
        body: {
          id: '2',
          name: 'Music',
          icon: 'music.png',
          order: 1,
          deviceIds: ['1'],
          startSequence: [
            { type: 'Command', deviceId: '1', command: 'InputCd' },
            { type: 'Delay', deviceId: '0', command: '', delay: 500 },
          ],
          stopSequence: [{ type: 'Command', deviceId: '1', command: 'PowerOff' }],
        },
      },
      {
        path: '/api/activity-save',
        body: expect.objectContaining({ id: '1', order: 2, type: 'Custom' }),
      },
    ]);
    // The list is read again: the Hub is the only source of truth.
    expect(http.get.mock.calls.filter(([path]) => path === '/api/activities')).toHaveLength(2);
  });

  it('saves what the Hub stores now when Retry resends a reorder', async () => {
    const { posts, http, snackbar } = renderScreen();
    await screen.findByRole('button', { name: 'More for Watch TV' });
    // Meanwhile another client renamed Music: the list read back after the failure has it.
    const renamed = list();
    renamed.activities = renamed.activities.map((activity) =>
      activity.id === '2' ? { ...activity, name: 'Music room' } : activity,
    );
    http.get.mockImplementation(async (path: string) =>
      path === '/api/inventory' ? inventory : renamed,
    );
    http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    await userEvent.click(screen.getByRole('button', { name: 'More for Watch TV' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Move down' }));
    await vi.waitFor(() => expect(snackbar.current?.message).toContain('Cannot reach the Hub'));

    const retry = snackbar.current?.action;
    snackbar.dismiss();
    posts.length = 0;
    retry?.onclick();

    await vi.waitFor(() => expect(posts).toHaveLength(2));
    expect(posts[0].body).toMatchObject({ id: '2', name: 'Music room', order: 1 });
  });

  it('changes the icon from the list, saved at once', async () => {
    const { posts, snackbar } = renderScreen();

    await userEvent.click(await screen.findByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Change icon' }));
    const sheet = screen.getByRole('dialog', { name: 'Change icon' });
    await userEvent.click(within(sheet).getByRole('radio', { name: 'Night' }));

    expect(posts).toEqual([
      { path: '/api/activity-save', body: expect.objectContaining({ id: '2', icon: 'night.png' }) },
    ]);
    expect(snackbar.current?.message).toBe('Icon of Music changed');
  });

  it('opens an activity’s keys on the remote picked among those paired', async () => {
    const { navigate } = renderScreen({ rfStatus: rfStatusFixture as RfStatusEvent });

    await userEvent.click(await screen.findByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Buttons' }));
    const sheet = screen.getByRole('dialog', { name: 'Keys of Music on which remote?' });
    expect(within(sheet).getByRole('button', { name: /Harmony Ultimate/ })).toBeInTheDocument();
    await userEvent.click(within(sheet).getByRole('button', { name: /Harmony Companion/ }));

    expect(navigate).toHaveBeenCalledWith('/settings/remotes/2/buttons/2');
    expect(screen.queryByRole('dialog', { name: /on which remote/ })).toBeNull();
  });

  it('opens the keys at once with one remote, and offers no Buttons entry without one', async () => {
    const one = { ...rfStatusFixture, slots: rfStatusFixture.slots.slice(1, 2) } as RfStatusEvent;
    const { navigate } = renderScreen({ rfStatus: one });

    await userEvent.click(await screen.findByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Buttons' }));
    expect(navigate).toHaveBeenCalledWith('/settings/remotes/2/buttons/2');

    document.body.innerHTML = '';
    renderScreen({ rfStatus: { ...rfStatusFixture, slots: [] } as RfStatusEvent });
    await userEvent.click(await screen.findByRole('button', { name: 'More for Music' }));
    expect(screen.queryByRole('menuitem', { name: 'Buttons' })).toBeNull();
  });

  it('deletes an activity only once confirmed', async () => {
    const { posts } = renderScreen();

    await userEvent.click(await screen.findByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Delete' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Delete Music?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(posts).toEqual([]);

    await userEvent.click(screen.getByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Delete' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));
    expect(posts).toEqual([{ path: '/api/activity-delete', body: { id: '2' } }]);
  });

  it('lets the user role run activities, and nothing more', async () => {
    renderScreen({ role: 'user' });

    expect(await screen.findByRole('button', { name: 'Start Music' })).toBeEnabled();
    expect(screen.queryByRole('button', { name: 'New activity' })).toBeNull();
    expect(screen.queryByRole('button', { name: /^More for/ })).toBeNull();
  });

  it('says when the list cannot be read and reads it again on Retry', async () => {
    const { http } = renderScreen({ fail: true });

    expect(
      await screen.findByText('The activities could not be read from the Hub.'),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(http.get.mock.calls.length).toBeGreaterThan(2);
  });

  it('says when Refresh cannot read the list again, over the list it keeps', async () => {
    const { http, snackbar } = renderScreen();
    await screen.findByRole('button', { name: 'Start Music' });
    const answer = http.get.getMockImplementation()!;
    http.get.mockImplementation(async (path: string) => {
      if (path === '/api/activities') throw new HubError('network', 'Cannot reach the Hub');
      return answer(path);
    });

    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(snackbar.current?.message).toBe(
      'The list could not be read again: Cannot reach the Hub',
    );
    expect(screen.getByRole('button', { name: 'Start Music' })).toBeInTheDocument();
    http.get.mockImplementation(answer);
    snackbar.current?.action?.onclick();
    await tick();
    expect(http.get).toHaveBeenLastCalledWith('/api/activities');
  });

  it('reads the list again and confirms when Retry deletes after a failure', async () => {
    const { http, snackbar } = renderScreen();
    http.post.mockRejectedValueOnce(new HubError('http', 'Activity is running'));
    await userEvent.click(await screen.findByRole('button', { name: 'More for Music' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Delete' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));
    expect(snackbar.current?.message).toBe('Could not delete Music: Activity is running');

    const reads = http.get.mock.calls.length;
    // The snackbar host closes it when its action is chosen.
    const retry = snackbar.current?.action;
    snackbar.dismiss();
    retry?.onclick();
    await vi.waitFor(() => expect(snackbar.current?.message).toBe('Music deleted'));
    expect(http.get.mock.calls.length).toBeGreaterThan(reads);
  });
});
