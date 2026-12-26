import { appHubHttp } from '../../lib/services/app-hub';
import { fireEvent, render, screen, within } from '@testing-library/svelte';
import { tick } from 'svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { initRemoteLayout, createRemoteLayoutStore } from '../../lib/design/remote-layout.svelte';
import { appStorage } from '../../lib/services/storage';
import AppSettingsScreen from '../settings/AppSettingsScreen.svelte';
import { setLocale } from '../../lib/i18n/index.svelte';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import { InventoryStore, type InventoryHttp } from '../../lib/services/inventory.svelte';
import type { RemoteLayouts } from '../../lib/services/remote-layouts';
import type { Device, RemoteSlotMap, RfStatusEvent, UserRole } from '../../lib/services/types';
import { deviceStateOnFixture, deviceStateUnknownFixture } from '../../test/fixtures/deviceState';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { sleepTimerStartedFixture } from '../../test/fixtures/sleepTimer';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import {
  lamp,
  movieActivity,
  radioActivity,
  receiver,
  streamer,
  remoteDevicesFixture,
  tv,
} from '../../test/fixtures/remote';
import { activityHarness, activityState } from '../../test/harness/activity-hub.svelte';
import { HOLD_BEAT_MS, REPEAT_DELAY_MS } from './key-press';
import { activityDevices } from './keys';
import { legacyDefaultGrid } from './legacy-layout';
import RemoteScreen from './RemoteScreen.svelte';

const stops: (() => void)[] = [];

/** A Hub with the single fixes of Fix it. */
const fixSnapshot = {
  ...snapshotFixture,
  hub: { ...snapshotFixture.hub, capabilities: ['activity_help_fix', 'activity_restart'] },
};

/** The Remote tab with "Watch a Movie" running on the living room devices. */
function setup({
  layouts = { ok: true, layouts: {} },
  maps = {},
  devices = remoteDevicesFixture,
  admin = true,
  session = { role: admin ? 'admin' : 'user' },
  rfStatus = null,
}: {
  /** The Hub's layouts, or the error its read fails with; a save replaces them. */
  layouts?: RemoteLayouts | Error;
  /** The button map of each paired remote, by slot (docs/API.md 7.6). */
  maps?: Record<number, RemoteSlotMap>;
  devices?: Device[];
  admin?: boolean;
  session?: { role: UserRole | null };
  /** The Harmony remotes paired. */
  rfStatus?: RfStatusEvent | null;
} = {}) {
  const harness = activityHarness({ state: activityState(movieActivity.id, 2) });
  stops.push(harness.stop);
  harness.http.get.mockImplementation(async (path: string) => {
    if (path === '/api/inventory') return { devices: structuredClone(devices) };
    if (path === '/api/ui-remote-layout') {
      if (layouts instanceof Error) throw layouts;
      return structuredClone(layouts);
    }
    if (path === '/api/rf/status') {
      return { slots: Object.keys(maps).map((slot) => ({ slot: Number(slot), active: true })) };
    }
    const slot = /^\/api\/rf-mapping\?slot=(\d)$/.exec(path)?.[1];
    if (slot) return structuredClone(maps[Number(slot)]);
    return { activities: [movieActivity, radioActivity], currentId: movieActivity.id, state: 2 };
  });
  const post = harness.http.post.getMockImplementation()!;
  harness.http.post.mockImplementation(async (path: string, body?: unknown) => {
    if (path === '/api/ui-remote-layout') layouts = structuredClone(body) as RemoteLayouts;
    return post(path, body);
  });
  const inventory = new InventoryStore(harness.http as unknown as InventoryHttp, harness.hub);
  const router = createRouter();
  render(RemoteScreen, {
    props: {
      control: harness.control,
      hub: Object.assign(harness.hub, { rfStatus }),
      inventory,
      session,
      noHub: false,
      http: harness.http as unknown as HubHttpClient,
    },
    context: routerContext(router),
  });
  const sends = () =>
    harness.http.post.mock.calls
      .filter(([path]) => path === '/api/ir-send')
      .map(([, body]) => body as { command: string; action?: string });
  /** Another client's save. */
  const store = (next: RemoteLayouts) => (layouts = next);
  return { ...harness, inventory, router, sends, store, user: userEvent.setup() };
}

/** A window this wide, and tall enough not to be a phone on its side; jsdom has no media queries. */
function windowWidth(width: number): void {
  vi.stubGlobal('matchMedia', (query: string) =>
    Object.assign(new EventTarget(), {
      matches: width >= Number(/min-width: (\d+)px/.exec(query)![1]),
    }),
  );
}

describe('RunningRemote', () => {
  beforeEach(async () => {
    initRemoteLayout().setPreference('standard');
    await setLocale('en');
  });

  afterEach(() => {
    vi.useRealTimers();
    vi.unstubAllGlobals();
    for (const stop of stops.splice(0)) stop();
  });

  it('has the volume above the arrows and three keys below', async () => {
    const order = (names: string[]) => {
      const buttons = screen.getAllByRole('button');
      return names.map((name) => buttons.indexOf(screen.getByRole('button', { name })));
    };
    const { user, sends } = setup();
    await findKeypad();
    const keys = order(['Volume down', 'Mute', 'Volume up', 'Up', 'OK', 'Home', 'Back', 'Exit']);
    expect(keys).toEqual([...keys].sort((a, b) => a - b));
    const below = screen.getByRole('group', { name: 'Below the arrows' });
    expect(within(below).getAllByRole('button')).toHaveLength(3);
    await user.click(within(below).getByRole('button', { name: 'Exit' }));
    expect(sends()).toEqual([expect.objectContaining({ command: 'Exit' })]);
  });

  it('shows no row below the arrows when its places are empty', async () => {
    const record = { sections: [{ keys: [{ key: 'back' }] }] };
    setup({ layouts: { layouts: { web_activity_1101: record } } });
    await findKeypad();
    expect(screen.getByRole('button', { name: 'Back' })).toBeEnabled();
    expect(screen.queryByRole('group', { name: 'Below the arrows' })).toBeNull();
  });

  it('remembers the layout from App settings, and keeps volume and mute on both pages', async () => {
    const settings = render(AppSettingsScreen);
    const choice = await screen.findByRole('combobox', { name: 'Control layout' });
    expect(choice).toHaveValue('standard');
    await userEvent.setup().selectOptions(choice, 'split');
    expect(createRemoteLayoutStore(appStorage()).preference).toBe('split');
    settings.unmount();
    const { user, sends } = setup();
    const keypad = within(await findKeypad());
    expect(screen.queryByRole('combobox', { name: 'Control layout' })).toBeNull();
    expect(keypad.getByRole('tabpanel', { name: 'Navigation' })).toBeVisible();
    // The places below the arrows are on their page.
    expect(keypad.getByRole('button', { name: 'Exit' })).toBeEnabled();
    expect(keypad.queryByRole('button', { name: 'Menu' })).toBeNull();
    const volume = keypad.getByRole('group', { name: 'Vol' });
    expect(within(volume).getByRole('button', { name: 'Volume up' })).toBeEnabled();
    await user.click(keypad.getByRole('tab', { name: 'Other keys' }));
    expect(keypad.getByRole('tabpanel', { name: 'Other keys' })).toBeVisible();
    expect(keypad.queryByRole('button', { name: 'OK' })).toBeNull();
    expect(keypad.queryByRole('button', { name: 'Exit' })).toBeNull();
    expect(keypad.getByRole('button', { name: 'Menu' })).toBeEnabled();
    expect(within(volume).getByRole('button', { name: 'Volume down' })).toBeEnabled();
    await user.click(within(volume).getByRole('button', { name: 'Mute' }));
    expect(sends().at(-1)?.command).toBe('Mute');
  });

  it('falls back to standard for an invalid stored value', () => {
    appStorage().set('remote-layout', 'unknown');
    expect(createRemoteLayoutStore(appStorage()).preference).toBe('standard');
  });

  it('shows in the grid the keys a device has a command for, and the whole block', async () => {
    setup({ devices: [{ ...streamer, commands: ['Menu'] }] });
    const keypad = within(await findKeypad());
    expect(keypad.getByRole('button', { name: 'Menu' })).toBeEnabled();
    expect(keypad.queryByRole('button', { name: 'Home' })).toBeNull();
    expect(keypad.getByRole('button', { name: 'Mute' })).toBeDisabled();
  });

  it.each(['standard', 'split'] as const)(
    'keeps saved PageUp reachable alongside TV ChannelUp in %s',
    async (layout) => {
      initRemoteLayout().setPreference(layout);
      const { user, sends } = setup({
        devices: remoteDevicesFixture.map((d) =>
          d.id === streamer.id ? { ...d, commands: ['PageUp', 'PageDown'] } : d,
        ),
        layouts: {
          ok: true,
          layouts: { activity_1101: { grid: [{ deviceId: streamer.id, command: 'PageUp' }] } },
        },
      });
      const keypad = await findKeypad();
      await fireEvent.keyDown(keypad, { key: 'PageDown' });
      await fireEvent.keyUp(keypad, { key: 'PageDown' });
      if (layout === 'split')
        await user.click(within(keypad).getByRole('tab', { name: 'Other keys' }));
      await user.click(within(keypad).getByRole('button', { name: 'Page up' }));
      await user.click(within(keypad).getByRole('button', { name: 'Page down' }));
      expect(sends().map(({ command }) => command)).toEqual(['PageDown', 'PageUp', 'PageDown']);
    },
  );

  it.each(['standard', 'split'] as const)(
    'leaves unbound page keys to the browser in %s',
    async (layout) => {
      initRemoteLayout().setPreference(layout);
      const { sends } = setup();
      const keypad = await findKeypad();
      for (const key of ['PageDown', 'PageUp']) {
        const event = new KeyboardEvent('keydown', { key, bubbles: true, cancelable: true });
        await fireEvent(keypad, event);
        expect(event.defaultPrevented).toBe(false);
      }
      expect(sends()).toEqual([]);
    },
  );

  it('distinguishes a swipe within OK from a tap and only pages on long horizontal swipes', async () => {
    initRemoteLayout().setPreference('split');
    const { sends } = setup();
    const keypad = within(await findKeypad());
    const stage = keypad.getByRole('tabpanel');
    const ok = keypad.getByRole('button', { name: 'OK' });
    async function drag(target: HTMLElement, dx: number, dy: number) {
      const start = { identifier: 7, clientX: 150, clientY: 100 };
      const end = { identifier: 7, clientX: 150 + dx, clientY: 100 + dy };
      await fireEvent.pointerDown(target, { button: 0 });
      await fireEvent.touchStart(target, { changedTouches: [start] });
      await fireEvent.touchMove(target, { changedTouches: [end] });
      await fireEvent.pointerUp(target, { button: 0 });
      await fireEvent.touchEnd(target, { changedTouches: [end] });
    }
    await drag(stage, -40, 0);
    expect(stage).toHaveAccessibleName('Navigation');
    await drag(stage, -80, 110);
    expect(stage).toHaveAccessibleName('Navigation');
    await drag(ok, -80, 5);
    expect(stage).toHaveAccessibleName('Other keys');
    expect(sends()).toEqual([]);
    await drag(stage, 80, 0);
    expect(stage).toHaveAccessibleName('Navigation');
    await drag(keypad.getByRole('button', { name: 'OK' }), 5, 1);
    await drag(keypad.getByRole('button', { name: 'OK' }), 20, 40);
    expect(sends().map((s) => s.command)).toEqual(['Select', 'Select']);
  });

  it('accepts a fresh swipe when a tab switch detached the original touch target', async () => {
    initRemoteLayout().setPreference('split');
    const { user } = setup();
    const keypad = within(await findKeypad());
    const ok = keypad.getByRole('button', { name: 'OK' });
    const first = { identifier: 1, clientX: 120, clientY: 90 };
    await fireEvent.touchStart(ok, { changedTouches: [first] });
    await user.click(keypad.getByRole('tab', { name: 'Other keys' }));
    expect(ok).not.toBeInTheDocument();
    await fireEvent.touchEnd(ok, { changedTouches: [first] });
    const stage = keypad.getByRole('tabpanel', { name: 'Other keys' });
    await fireEvent.touchStart(stage, { changedTouches: [{ ...first, identifier: 2 }] });
    await fireEvent.touchEnd(stage, {
      changedTouches: [{ ...first, identifier: 2, clientX: 230 }],
    });
    expect(stage).toHaveAccessibleName('Navigation');
  });

  it('clears a cancelled swipe without paging and takes Enter on the stage as OK', async () => {
    initRemoteLayout().setPreference('split');
    const { sends } = setup();
    const stage = within(await findKeypad()).getByRole('tabpanel');
    await fireEvent.keyDown(stage, { key: 'Enter' });
    await fireEvent.keyUp(stage, { key: 'Enter' });
    expect(sends().map((s) => s.command)).toEqual(['Select']);
    const start = { identifier: 1, clientX: 150, clientY: 100 };
    const end = { ...start, clientX: 50 };
    await fireEvent.touchStart(stage, { changedTouches: [start] });
    await fireEvent.touchMove(stage, { changedTouches: [end] });
    await fireEvent.touchCancel(stage, { changedTouches: [end] });
    expect(stage).toHaveAccessibleName('Navigation');
    await fireEvent.touchStart(stage, { changedTouches: [{ ...start, identifier: 2 }] });
    await fireEvent.touchEnd(stage, { changedTouches: [{ ...end, identifier: 2 }] });
    expect(stage).toHaveAccessibleName('Other keys');
  });

  it('tracks only the finger that started on the stage while volume is held', async () => {
    initRemoteLayout().setPreference('split');
    setup();
    const stage = within(await findKeypad()).getByRole('tabpanel');
    const volume = { identifier: 1, clientX: 317, clientY: 625 };
    const tap = { identifier: 2, clientX: 76, clientY: 561 };
    await fireEvent.touchStart(stage, { touches: [volume, tap], changedTouches: [tap] });
    await fireEvent.touchEnd(stage, { changedTouches: [tap] });
    expect(stage).toHaveAccessibleName('Navigation');
    await fireEvent.touchStart(stage, { changedTouches: [volume] });
    await fireEvent.touchStart(stage, { changedTouches: [tap] });
    await fireEvent.touchEnd(stage, { changedTouches: [tap] });
    expect(stage).toHaveAccessibleName('Navigation');
    await fireEvent.touchEnd(stage, { changedTouches: [{ ...volume, clientX: 180 }] });
    expect(stage).toHaveAccessibleName('Other keys');
  });

  it('releases a held key on a page change without sending tab navigation to the hub', async () => {
    initRemoteLayout().setPreference('split');
    const { sends } = setup();
    const keypad = await findKeypad();
    const navigation = within(keypad).getByRole('tab', { name: 'Navigation' });
    vi.useFakeTimers();
    await fireEvent.keyDown(keypad, { key: 'ArrowUp' });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    await fireEvent.keyDown(navigation, { key: 'ArrowRight' });
    await fireEvent.keyUp(navigation, { key: 'ArrowRight' });
    await vi.advanceTimersByTimeAsync(HOLD_BEAT_MS * 2);
    expect(within(keypad).getByRole('tab', { name: 'Other keys' })).toHaveAttribute(
      'aria-selected',
      'true',
    );
    expect(sends().map(({ action }) => action)).toEqual(['press', 'release']);
  });

  it('heads the remote with the activity, its devices and Power, which turns it off at once', async () => {
    const { http, user } = setup();

    expect(await screen.findByRole('heading', { name: 'Watch a Movie' })).toBeInTheDocument();
    expect(screen.getByText('AV Receiver, Streaming Box, Living Room TV')).toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: 'Turn off' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-stop', {});
  });

  it('has the sleep timer of the Hub in the header, with the minutes left', async () => {
    const { http, push, user } = setup();
    await screen.findByRole('heading', { name: 'Watch a Movie' });
    expect(screen.queryByRole('button', { name: 'Sleep timer' })).toBeNull();

    const { hub } = snapshotFixture;
    push({ snapshot: { ...snapshotFixture, hub: { ...hub, capabilities: ['sleep_timer'] } } });
    const timer = await screen.findByRole('button', { name: 'Sleep timer' });
    await user.click(timer);
    await user.click(screen.getByRole('menuitem', { name: '1 hour' }));
    expect(http.post).toHaveBeenCalledWith('/api/sleep-timer', {
      minutes: 60,
      activity: movieActivity.id,
    });

    push({
      sleepTimer: { ...sleepTimerStartedFixture, activity: movieActivity.id, remainingS: 1500 },
    });
    // The header has no room for the words: they are the button's name and its tooltip.
    await vi.waitFor(() => expect(timer).toHaveAccessibleName('Off in 25 minutes'));
    expect(timer).toHaveAttribute('title', 'Off in 25 minutes');
    expect(timer).toHaveTextContent('');
  });

  it('switches to another activity from the activity name', async () => {
    const { http, user } = setup();

    await user.click(await screen.findByRole('button', { name: 'Watch a Movie' }));
    const sheet = screen.getByRole('dialog', { name: 'Switch activity' });
    expect(within(sheet).queryByRole('button', { name: /Watch a Movie/ })).toBeNull();
    await user.click(within(sheet).getByRole('button', { name: /Radio/ }));

    expect(http.post).toHaveBeenCalledWith('/api/activity-start', { activity: radioActivity.id });
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('turns everything off from Switch activity', async () => {
    const { http, user } = setup();

    await user.click(await screen.findByRole('button', { name: 'Watch a Movie' }));
    await user.click(screen.getByRole('button', { name: 'Turn everything off' }));

    expect(http.post).toHaveBeenCalledWith('/api/activity-stop', {});
  });

  describe('under the activity bar', () => {
    const edit = () => screen.queryByRole('link', { name: 'Edit web remote' });

    it.each([600, 1100])('keeps only the heading of its header at %i px', async (width) => {
      windowWidth(width);
      setup();
      await findKeypad();

      expect(screen.getByRole('heading', { level: 1, name: 'Watch a Movie' })).toHaveAttribute(
        'tabindex',
        '-1',
      );
      expect(screen.queryByRole('button', { name: 'Watch a Movie' })).toBeNull();
      expect(screen.queryByRole('button', { name: 'Turn off' })).toBeNull();
      expect(screen.queryByText('AV Receiver, Streaming Box, Living Room TV')).toBeNull();
      // The devices stay one click away, under the keypad.
      expect(screen.getByRole('group', { name: 'Devices' })).toBeInTheDocument();
    });

    it('has the whole header on a phone', async () => {
      windowWidth(599);
      const { push } = setup();
      await findKeypad();

      expect(screen.getByRole('button', { name: 'Watch a Movie' })).toBeInTheDocument();
      expect(screen.getByRole('button', { name: 'Turn off' })).toBeInTheDocument();
      // Short of room there: the buttons of the remote are after its keys, with their text.
      const more = within(await findKeypad()).getByRole('button', { name: 'More keys' });
      expect(more).toHaveTextContent('More keys');
      expect(more.nextElementSibling).toBe(edit());

      push({ snapshot: fixSnapshot });
      const restart = screen.getByRole('button', { name: 'Restart' });
      expect(restart).toHaveTextContent('Restart');
      expect(more.nextElementSibling).toBe(restart);
      expect(restart.nextElementSibling).toBe(edit());
    });

    it('still shows a failed start', async () => {
      windowWidth(1100);
      const { control } = setup();
      await findKeypad();
      control.failure = {
        target: movieActivity.id,
        activity: movieActivity.id,
        count: 1,
        steps: [],
      };

      expect(await screen.findByRole('alert')).toHaveTextContent('Watch a Movie');
      expect(screen.getByRole('button', { name: 'Retry' })).toBeInTheDocument();
    });

    const names = (scope: HTMLElement) =>
      [...scope.querySelectorAll('button, a')].map((action) => action.getAttribute('title'));

    it.each([600, 1100])(
      'has the buttons of the remote beside its name at %i px',
      async (width) => {
        windowWidth(width);
        const { push } = setup({ rfStatus: rfStatusFixture as RfStatusEvent });
        push({ snapshot: fixSnapshot });
        const keypad = await findKeypad();

        const header = screen.getByRole('heading', { level: 1 }).parentElement!;
        expect(names(header)).toEqual([
          'More keys',
          'Edit web remote',
          'Edit remotes',
          'Restart',
          'Fix it',
        ]);
        for (const name of names(header)) expect(screen.getAllByLabelText(name!)).toHaveLength(1);
        expect(within(keypad).queryByRole('button', { name: 'More keys' })).toBeNull();
        expect(within(header).getByRole('link', { name: 'Edit remotes' })).toHaveAttribute(
          'href',
          `#/settings/remotes/1/buttons/${movieActivity.id}`,
        );
      },
    );

    it('has only More keys, Restart and Fix it there for a user', async () => {
      windowWidth(1100);
      const { push } = setup({ admin: false, rfStatus: rfStatusFixture as RfStatusEvent });
      push({ snapshot: fixSnapshot });
      await findKeypad();
      expect(names(screen.getByRole('heading', { level: 1 }).parentElement!)).toEqual([
        'More keys',
        'Restart',
        'Fix it',
      ]);
    });

    it('opens More keys, and gives the focus back to its button', async () => {
      windowWidth(1100);
      const { user } = setup();
      await findKeypad();
      const more = screen.getByRole('button', { name: 'More keys' });
      await user.click(more);
      expect(screen.getByRole('dialog', { name: 'More keys' })).toBeInTheDocument();
      await user.keyboard('{Escape}');
      expect(more).toHaveFocus();
    });

    it('offers it to admins only, once the session says so', async () => {
      const session = $state<{ role: UserRole | null }>({ role: null });
      setup({ session });
      await findKeypad();
      expect(edit()).toBeNull();

      session.role = 'admin';
      await vi.waitFor(() =>
        expect(edit()).toHaveAttribute('href', `#/remote/edit/${movieActivity.id}`),
      );
      session.role = 'user';
      await vi.waitFor(() => expect(edit()).toBeNull());
    });
  });

  describe('Fix it', () => {
    const fix = () => screen.queryByRole('button', { name: 'Fix it' });

    it('shows once the Hub has the single fixes, for every role, and opens the sheet', async () => {
      const { push, user } = setup({ admin: false });
      await findKeypad();
      expect(fix()).toBeNull();

      push({ snapshot: fixSnapshot });
      await user.click(fix()!);
      expect(screen.getByRole('dialog', { name: 'Something not right?' })).toBeInTheDocument();
      expect(screen.queryByRole('button', { name: /^Resend everything/ })).toBeNull();
    });

    it('is in the header on a phone', async () => {
      windowWidth(599);
      const { push } = setup();
      push({ snapshot: fixSnapshot });
      expect(await findKeypad()).not.toContainElement(fix());
      expect(fix()).toBeInTheDocument();
    });
  });

  describe('Restart', () => {
    const restart = () => screen.queryByRole('button', { name: 'Restart' });
    const supported = {
      ...snapshotFixture,
      hub: { ...snapshotFixture.hub, capabilities: ['activity_restart'] },
    };
    const restarts = (http: { post: { mock: { calls: unknown[][] } } }) =>
      http.post.mock.calls.filter(([path]) => path === '/api/activity-restart');

    it('shows once the Hub can restart, for every role, and asks before it sends', async () => {
      const { http, push, user } = setup({ admin: false });
      await findKeypad();
      expect(restart()).toBeNull();

      push({ snapshot: supported });
      await user.click(restart()!);
      const dialog = screen.getByRole('dialog', { name: `Restart ${movieActivity.name}?` });
      await user.click(within(dialog).getByRole('button', { name: 'Cancel' }));
      expect(restarts(http)).toEqual([]);

      await user.click(restart()!);
      await user.click(
        within(screen.getByRole('dialog', { name: `Restart ${movieActivity.name}?` })).getByRole(
          'button',
          { name: 'Restart' },
        ),
      );
      expect(restarts(http)).toEqual([['/api/activity-restart', { activity: movieActivity.id }]]);
      expect(screen.queryByRole('dialog', { name: `Restart ${movieActivity.name}?` })).toBeNull();
    });

    it('reports a refusal', async () => {
      const { control, http, push, user } = setup();
      await findKeypad();
      push({ snapshot: supported });
      const post = http.post.getMockImplementation()!;
      http.post.mockImplementation(async (path: string, body?: unknown) => {
        if (path === '/api/activity-restart') throw new Error('Interlock busy');
        return post(path, body);
      });
      await user.click(restart()!);
      await user.click(
        within(screen.getByRole('dialog', { name: `Restart ${movieActivity.name}?` })).getByRole(
          'button',
          { name: 'Restart' },
        ),
      );
      await vi.waitFor(() =>
        expect(control.error).toEqual({
          action: 'restart',
          activity: movieActivity.id,
          message: 'Interlock busy',
        }),
      );
    });
  });

  describe('the state strip', () => {
    const strips = () =>
      screen.queryAllByRole('list', { name: /^Device state/ }).map((strip) =>
        within(strip)
          .getAllByRole('listitem')
          .map((item) => item.textContent?.trim()),
      );

    it('names each device of the activity that has a state, and says what it reports', async () => {
      const { hub, push } = setup();
      await findKeypad();
      expect(strips()).toEqual([]);

      push({
        deviceStates: {
          [tv.id]: { ...deviceStateOnFixture, device: tv.id },
          [streamer.id]: { ...deviceStateUnknownFixture, device: streamer.id },
          [lamp.id]: { ...deviceStateOnFixture, device: lamp.id },
        },
      });
      // The receiver has no state source, and the lamp is not in the activity.
      expect(strips()).toEqual([
        ['Streaming Box · State unknown'],
        ['Living Room TV · On', 'HDMI 1', 'Vol 35', 'Playing', 'Example App'],
      ]);

      push({
        deviceStates: {
          ...hub.deviceStates,
          [tv.id]: { ...deviceStateOnFixture, device: tv.id, power: 'off', input: null },
        },
      });
      expect(strips()).toContainEqual(['Living Room TV · Off']);
    });
  });

  it('sends a key when it is let go, and says what it sent', async () => {
    const { sends, user } = setup();

    await user.click(await within(await findKeypad()).findByRole('button', { name: 'OK' }));

    expect(sends()).toEqual([{ deviceId: '3002', command: 'Select', live: true }]);
    expect(screen.getByRole('status')).toHaveTextContent('OK → Streaming Box · Select');
  });

  describe('the keys the Buttons step chose', () => {
    // The receiver's name reads as the sound device; the TV has volume keys too.
    const marantz = { ...receiver, name: 'Marantz' };
    const tvWithVolume = { ...tv, commands: [...tv.commands, { name: 'VolumeUp' }] };
    const volumeToTv: RemoteSlotMap = {
      activities: {
        [movieActivity.id]: {
          VolumeUp: { action: 'device_cmd', deviceId: tv.id, command: 'VolumeUp' },
          Number1: { action: 'device_cmd', deviceId: tv.id, command: 'Number1' },
        },
      },
    };

    it('sends the volume to the device step 4 chose, not to the receiver its name suggests', async () => {
      const { sends, user } = setup({
        devices: [marantz, streamer, tvWithVolume, lamp],
        maps: { 2: volumeToTv },
      });
      const keypad = within(await findKeypad());
      const volumeUp = keypad.getByRole('button', { name: 'Volume up' });

      await fireEvent.pointerEnter(volumeUp, { pointerType: 'mouse' });
      expect(screen.getByText('Volume up → Living Room TV · VolumeUp')).toBeInTheDocument();
      await user.click(volumeUp);
      await user.click(keypad.getByRole('button', { name: 'Volume down' }));

      // Volume down is not in the map: it keeps the guess.
      expect(sends()).toEqual([
        { deviceId: tv.id, command: 'VolumeUp', live: true },
        { deviceId: marantz.id, command: 'VolumeDown', live: true },
      ]);
    });

    it('sends the step of a key the map gives a slider, clicked, held and from the keyboard', async () => {
      const dimmer: Device = {
        id: '3009',
        name: 'Dimmer',
        type: 'HomeAssistant',
        commands: [{ name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } }],
      };
      const step = (by: number) => ({
        action: 'device_cmd',
        deviceId: dimmer.id,
        command: 'Brightness',
        by,
      });
      const { sends, user } = setup({
        devices: [marantz, streamer, tvWithVolume, dimmer],
        maps: {
          1: { activities: { [movieActivity.id]: { VolumeUp: step(5), DirectionUp: step(-5) } } },
        },
      });
      const keypad = await findKeypad();
      const volumeUp = within(keypad).getByRole('button', { name: 'Volume up' });
      const sent = { deviceId: dimmer.id, command: 'Brightness', live: true };

      await user.click(volumeUp);
      expect(sends()).toEqual([{ ...sent, by: 5 }]);
      // Enter on the key, or a screen reader's press: a click without a pointer.
      await fireEvent.click(volumeUp, { detail: 0 });
      expect(sends()).toEqual([
        { ...sent, by: 5 },
        { ...sent, by: 5 },
      ]);

      vi.useFakeTimers();
      await fireEvent.pointerDown(volumeUp, { button: 0 });
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
      await fireEvent.pointerUp(volumeUp, { button: 0 });
      await vi.advanceTimersByTimeAsync(0);
      await fireEvent.keyDown(keypad, { key: 'ArrowUp' });
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
      await fireEvent.keyUp(keypad, { key: 'ArrowUp' });
      await vi.advanceTimersByTimeAsync(0);
      expect(sends().slice(2)).toEqual(
        [5, -5].flatMap((by) =>
          ['press', 'hold', 'release'].map((action) =>
            expect.objectContaining({ ...sent, action, by }),
          ),
        ),
      );
    });

    it('sends a key saved in the layout over the step’s choice', async () => {
      const devices = [marantz, streamer, tvWithVolume, lamp];
      const grid = legacyDefaultGrid(activityDevices(movieActivity, devices));
      // The legacy remote's VOL + given to the receiver again, under a caption of the user's.
      grid[10] = { deviceId: marantz.id, command: 'VolumeUp', label: 'Louder' };
      const { sends, user, http } = setup({
        devices,
        maps: { 1: volumeToTv },
        layouts: { ok: true, layouts: { activity_1101: { grid } } },
      });
      await vi.waitFor(() => expect(http.get).toHaveBeenCalledWith('/api/rf-mapping?slot=1'));

      // The key shows the user's caption in place of its icon.
      const louder = within(await findKeypad()).getByRole('button', { name: 'Louder' });
      expect(louder).toHaveTextContent('Louder');
      await user.click(louder);

      expect(sends()).toEqual([{ deviceId: marantz.id, command: 'VolumeUp', live: true }]);
    });

    it('picks the number pad’s device the step chose', async () => {
      const { user } = setup({ maps: { 1: volumeToTv } });
      await user.click(within(await findKeypad()).getByRole('button', { name: 'More keys' }));
      const pad = within(screen.getByRole('dialog', { name: 'More keys' })).getByRole('region', {
        name: 'Number pad',
      });

      await vi.waitFor(() =>
        expect(within(pad).getByRole('button', { name: 'Living Room TV' })).toHaveAttribute(
          'aria-pressed',
          'true',
        ),
      );
    });

    it.each([
      ['answer', ['Stop', 'Replay']],
      ['fail', ['Replay']],
    ] as const)(
      'shows no key before the maps, read after the layout, %s: none moves then',
      async (end, playback) => {
        // Stop is found by no name: only the map gives the activity one.
        const box = { ...streamer, commands: ['Halt', 'SkipBack'] };
        const stop = { action: 'device_cmd', deviceId: box.id, command: 'Halt' };
        const { http } = setup({
          devices: [box],
          maps: { 1: { activities: { [movieActivity.id]: { Stop: stop } } } },
        });
        const answer = http.get.getMockImplementation()!;
        let release = () => {};
        const held = new Promise<void>((done) => (release = done));
        http.get.mockImplementation(async (path: string) => {
          if (path !== '/api/rf-mapping?slot=1') return answer(path);
          await held;
          if (end === 'fail') throw new Error('no answer');
          return answer(path);
        });

        await vi.waitFor(() => expect(http.get).toHaveBeenCalledWith('/api/rf-mapping?slot=1'));
        const read = http.get.mock.calls.findIndex(([path]) => path === '/api/ui-remote-layout');
        await http.get.mock.results[read]!.value;
        await tick();
        expect(screen.queryByRole('group', { name: 'Keypad' })).toBeNull();

        release();
        const section = within(await findKeypad()).getByRole('region', { name: 'Playback' });
        const keys = within(section).getAllByRole('button');
        expect(keys.map((key) => key.getAttribute('aria-label') ?? key.textContent)).toEqual(
          playback,
        );
      },
    );

    it('keeps the guess when the remotes cannot be read', async () => {
      const { sends, user, http } = setup({ maps: { 1: volumeToTv } });
      http.get.mockImplementation(async (path: string) => {
        if (path === '/api/inventory') return { devices: structuredClone(remoteDevicesFixture) };
        if (path === '/api/ui-remote-layout') return { ok: true, layouts: {} };
        if (path === '/api/rf/status') throw new Error('rf off');
        return {
          activities: [movieActivity, radioActivity],
          currentId: movieActivity.id,
          state: 2,
        };
      });

      await user.click(within(await findKeypad()).getByRole('button', { name: 'Volume up' }));

      expect(sends()).toEqual([{ deviceId: receiver.id, command: 'VolumeUp', live: true }]);
      expect(screen.queryByRole('alert')).toBeNull();
    });
  });

  it('sends nothing for a key that slides off before it is let go', async () => {
    const { sends } = setup();
    const ok = within(await findKeypad()).getByRole('button', { name: 'OK' });

    await fireEvent.pointerDown(ok, { button: 0, clientX: 0, clientY: 0 });
    await fireEvent.pointerMove(ok, { clientX: 80, clientY: 80 });
    await fireEvent.pointerUp(ok, { button: 0 });

    expect(sends()).toEqual([]);
  });

  it('presses a held volume key, repeats it natively, and lets it go; a click is one tap', async () => {
    const { sends } = setup();
    const volumeUp = within(await findKeypad()).getByRole('button', { name: 'Volume up' });
    vi.useFakeTimers();

    await fireEvent.pointerDown(volumeUp, { button: 0 });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
    await fireEvent.pointerUp(volumeUp, { button: 0 });
    await vi.advanceTimersByTimeAsync(0);

    await fireEvent.pointerDown(volumeUp, { button: 0 });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS - 1);
    await fireEvent.pointerUp(volumeUp, { button: 0 });
    await vi.advanceTimersByTimeAsync(0);

    const press = { deviceId: '3001', command: 'VolumeUp', live: true };
    expect(sends()).toEqual([
      { ...press, action: 'press' },
      { ...press, action: 'hold' },
      { ...press, action: 'release' },
      press,
    ]);
  });

  it('fires Mute once however long it is held', async () => {
    const { sends } = setup();
    const mute = within(await findKeypad()).getByRole('button', { name: 'Mute' });
    vi.useFakeTimers();

    await fireEvent.pointerDown(mute, { button: 0 });
    await vi.advanceTimersByTimeAsync(2000);
    await fireEvent.pointerUp(mute, { button: 0 });
    await vi.advanceTimersByTimeAsync(0);

    expect(sends()).toEqual([{ deviceId: '3001', command: 'Mute', live: true }]);
  });

  it('maps the arrow keys, Enter and Backspace to the D-pad, OK and Back', async () => {
    const { sends, user } = setup();
    (await findKeypad()).focus();

    await user.keyboard('{ArrowUp}{Enter}{Backspace}');

    const to = (command: string, action?: string) => ({
      deviceId: '3002',
      command,
      ...(action && { action }),
      live: true,
    });
    expect(sends()).toEqual([to('DirectionUp'), to('Select'), to('Back')]);
  });

  it('leaves the browser its shortcuts with Alt, Ctrl or Meta', async () => {
    const { sends, user } = setup();
    (await findKeypad()).focus();

    await user.keyboard('{Alt>}{ArrowLeft}{/Alt}{Control>}{Backspace}{/Control}');
    await user.keyboard('{Meta>}{ArrowUp}{/Meta}');

    expect(sends()).toEqual([]);
  });

  it('takes Enter on a focused key as that key, not OK', async () => {
    const { sends, user } = setup();
    within(await findKeypad())
      .getByRole('button', { name: 'Mute' })
      .focus();

    await user.keyboard('{Enter}');

    expect(sends()).toEqual([{ deviceId: '3001', command: 'Mute', live: true }]);
  });

  it('presses nothing for a key already held down when the keypad got the focus', async () => {
    const { sends } = setup();
    const keypad = await findKeypad();

    await fireEvent.keyDown(keypad, { key: 'ArrowUp', repeat: true });
    await fireEvent.keyUp(keypad, { key: 'ArrowUp' });

    expect(sends()).toEqual([]);
  });

  it('keeps an arrow key held while the focus moves between the keys', async () => {
    const { sends } = setup();
    const keypad = await findKeypad();
    vi.useFakeTimers();

    await fireEvent.keyDown(keypad, { key: 'ArrowUp' });
    await fireEvent.focusOut(keypad, {
      relatedTarget: within(keypad).getByRole('button', { name: 'OK' }),
    });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
    await fireEvent.keyUp(keypad, { key: 'ArrowUp' });
    await vi.advanceTimersByTimeAsync(0);

    expect(sends().map(({ action }) => action)).toEqual(['press', 'hold', 'release']);
  });

  it('lets a held key go when the page is left for another window, tab or app', async () => {
    const { sends } = setup();
    const keypad = await findKeypad();
    const volumeUp = within(keypad).getByRole('button', { name: 'Volume up' });
    const hide = () => {
      vi.spyOn(document, 'visibilityState', 'get').mockReturnValue('hidden');
      document.dispatchEvent(new Event('visibilitychange'));
    };
    const leaves = [
      () => window.dispatchEvent(new Event('blur')),
      () => window.dispatchEvent(new Event('pagehide')),
      hide,
    ];
    vi.useFakeTimers();

    for (const leave of leaves) {
      await fireEvent.pointerDown(volumeUp, { button: 0 });
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
      leave();
      await vi.advanceTimersByTimeAsync(0);
      vi.restoreAllMocks();
      // It no longer looks pressed either, should the page come back from the cache.
      expect(volumeUp).not.toHaveClass('pressed');
    }
    // A key held from the keyboard too.
    for (const leave of leaves) {
      await fireEvent.keyDown(keypad, { key: 'ArrowUp' });
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
      leave();
      await vi.advanceTimersByTimeAsync(0);
      vi.restoreAllMocks();
    }

    expect(sends().map(({ command, action }) => `${command} ${action}`)).toEqual([
      ...Array(3).fill(['VolumeUp press', 'VolumeUp release']).flat(),
      ...Array(3).fill(['DirectionUp press', 'DirectionUp release']).flat(),
    ]);
  });

  it.each([
    ['closes', () => window.dispatchEvent(new Event('pagehide'))],
    [
      'is hidden',
      () => {
        vi.spyOn(document, 'visibilityState', 'get').mockReturnValue('hidden');
        document.dispatchEvent(new Event('visibilitychange'));
      },
    ],
  ])(
    'sends the release at once when the page %s, ahead of a press not yet answered',
    async (_, leave) => {
      const { http, sends } = setup();
      const keypad = await findKeypad();
      const answer = http.post.getMockImplementation();
      http.post.mockImplementation(async (path: string, body: unknown) =>
        (body as { action?: string }).action === 'press'
          ? new Promise(() => undefined)
          : answer?.(path, body),
      );
      vi.useFakeTimers();

      await fireEvent.pointerDown(within(keypad).getByRole('button', { name: 'Volume up' }), {
        button: 0,
      });
      await fireEvent.keyDown(keypad, { key: 'ArrowUp' });
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
      leave();
      await vi.advanceTimersByTimeAsync(0);
      vi.restoreAllMocks();

      expect(sends().map(({ command, action }) => `${command} ${action}`)).toEqual(
        expect.arrayContaining(['VolumeUp release', 'DirectionUp release']),
      );
    },
  );

  it('lets a held key go when the keypad goes away', async () => {
    const { sends } = setup();
    const volumeUp = within(await findKeypad()).getByRole('button', { name: 'Volume up' });
    vi.useFakeTimers();

    await fireEvent.pointerDown(volumeUp, { button: 0 });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    await fireEvent.click(screen.getByRole('tab', { name: 'Keyboard' }));
    await vi.advanceTimersByTimeAsync(0);

    expect(sends().map(({ action }) => action)).toEqual(['press', 'release']);
  });

  it('presses nothing with the right or middle button', async () => {
    const { sends } = setup();
    const ok = within(await findKeypad()).getByRole('button', { name: 'OK' });

    for (const button of [1, 2]) {
      await fireEvent.pointerDown(ok, { button });
      await fireEvent.pointerUp(ok, { button });
    }

    expect(sends()).toEqual([]);
  });

  it('previews what the key under the mouse sends, without announcing it', async () => {
    setup();
    const guide = within(await findKeypad()).getByRole('button', { name: 'Exit' });

    await fireEvent.pointerEnter(guide, { pointerType: 'mouse' });
    expect(screen.getByText('Exit → Living Room TV · Exit')).not.toHaveAttribute('role');
    await fireEvent.pointerLeave(guide, { pointerType: 'mouse' });
    expect(screen.queryByText('Exit → Living Room TV · Exit')).toBeNull();
  });

  it('offers the keyboard and touchpad only with a Bluetooth device', async () => {
    const { user } = setup();

    await user.click(await screen.findByRole('tab', { name: 'Keyboard' }));
    const panel = screen.getByRole('tabpanel');
    expect(panel).toHaveTextContent('Target: Streaming Box');
    expect(within(panel).getByRole('group', { name: 'Keyboard' })).toBeInTheDocument();
    expect(screen.queryByRole('group', { name: 'Keypad' })).toBeNull();

    await user.click(screen.getByRole('tab', { name: 'Touchpad' }));
    expect(within(screen.getByRole('tabpanel')).getByRole('application')).toHaveAccessibleName(
      'Touchpad',
    );
  });

  it('has no modes without a Bluetooth device', async () => {
    setup({ devices: remoteDevicesFixture.filter((device) => device.type !== 'BT') });

    await findKeypad();
    expect(screen.queryByRole('tab')).toBeNull();
  });

  it('shows the saved on-screen buttons in the grid, without those whose device is gone', async () => {
    const grid = [
      { deviceId: '3003', command: 'PowerToggle', label: 'TV power', variant: 'danger' },
      { deviceId: '9999', command: 'Power', label: 'Deleted device' },
    ];
    setup({ layouts: { ok: true, layouts: { activity_1101: { grid } } } });
    const onScreen = within(await findKeypad()).getByRole('region', { name: 'On-screen buttons' });
    const buttons = within(onScreen).getAllByRole('button');
    expect(buttons.map((key) => key.textContent)).toEqual(['TV power']);
    expect(buttons[0]).toHaveAttribute('data-tint', 'red');
  });

  it('shows the web remote’s own record: its sections and gaps, without a hidden block', async () => {
    const { user, sends } = setup({
      layouts: {
        ok: true,
        layouts: {
          web_activity_1101: {
            block: { hidden: true },
            sections: [{ title: 'My keys', keys: [{ key: 'back' }, null, { key: 'mute' }] }],
          },
        },
      },
    });
    const keypad = await findKeypad();
    const section = within(keypad).getByRole('region', { name: 'My keys' });
    expect(within(section).getAllByRole('button')).toHaveLength(2);
    expect(within(section).getByRole('button', { name: 'Mute' }).parentElement).toHaveProperty(
      'childElementCount',
      3,
    );
    expect(within(keypad).queryByRole('button', { name: 'OK' })).toBeNull();
    keypad.focus();
    await user.keyboard('{ArrowUp}{Enter}{Backspace}');
    expect(sends().map(({ command }) => command)).toEqual(['Back']);
  });

  describe('More keys', () => {
    async function openMore(devices = remoteDevicesFixture) {
      const harness = setup({
        devices,
        layouts: {
          ok: true,
          layouts: {
            activity_1101: {
              grid: [
                { deviceId: '3003', command: 'PowerToggle', label: 'TV power' },
                { deviceId: '9999', command: 'Power', label: 'Deleted device' },
              ],
            },
          },
        },
      });
      await harness.user.click(
        within(await findKeypad()).getByRole('button', { name: 'More keys' }),
      );
      return { ...harness, sheet: screen.getByRole('dialog', { name: 'More keys' }) };
    }

    it('sends the digits to the device picked, under the name that device gives them', async () => {
      const { sheet, sends, user } = await openMore();
      const pad = within(sheet).getByRole('region', { name: 'Number pad' });

      await user.click(within(pad).getByRole('button', { name: '1' }));
      expect(within(pad).getByRole('button', { name: '3' })).toBeDisabled();
      await user.click(within(pad).getByRole('button', { name: 'Living Room TV' }));
      await user.click(within(pad).getByRole('button', { name: '3' }));

      expect(sends()).toEqual([
        { deviceId: '3002', command: '1', live: true },
        { deviceId: '3003', command: 'Number3', live: true },
      ]);
    });

    it('pins a command locally without sending it and restores it on reopening', async () => {
      const { sheet, sends, user } = await openMore();
      const button = (name: string) => within(sheet).getByRole('button', { name });
      await user.click(button('All device commands'));
      await user.click(button('Pin InputHdmi1'));
      await user.click(within(sheet).getAllByRole('button', { name: 'Back' })[0]!);
      await user.click(button('All device commands'));
      expect(button('Pin InputHdmi1')).toHaveAttribute('aria-pressed', 'true');
      expect(
        within(sheet).getByRole('list', { name: receiver.name }).querySelector('button'),
      ).toHaveAccessibleName(/^InputHdmi1/);
      await user.click(button('Pin InputHdmi1'));
      expect(button('Pin InputHdmi1')).toHaveAttribute('aria-pressed', 'false');
      expect(button('Pin InputHdmi1')).toHaveFocus();
      await user.click(within(sheet).getAllByRole('button', { name: 'Back' })[0]!);
      await user.click(button('All device commands'));
      expect(button('Pin InputHdmi1')).toHaveAttribute('aria-pressed', 'false');
      expect(sends()).toEqual([]);
    });

    it('isolates identical commands on different devices', async () => {
      const { sheet, user } = await openMore();
      await user.click(within(sheet).getByRole('button', { name: 'All device commands' }));
      const [first, second] = within(sheet).getAllByRole('button', { name: 'Pin DirectionUp' });
      await user.click(first!);
      expect(first).toHaveFocus();
      expect(first).toHaveAttribute('aria-pressed', 'true');
      expect(second).toHaveAttribute('aria-pressed', 'false');
      await user.click(first!);
    });

    it('keeps a pin across a command rename when the ID stays the same', async () => {
      const command = { id: 0, name: 'Before rename' };
      const devices = remoteDevicesFixture.map((d) =>
        d.id === receiver.id ? { ...d, commands: [...d.commands, command] } : d,
      );
      const { sheet, user, inventory } = await openMore(devices);
      const button = (name: string) => within(sheet).getByRole('button', { name });
      await user.click(button('All device commands'));
      await user.click(button('Pin Before rename'));
      await user.click(within(sheet).getAllByRole('button', { name: 'Back' })[0]!);
      command.name = 'After rename';
      await inventory.load();
      await user.click(button('All device commands'));
      expect(button('Pin After rename')).toHaveAttribute('aria-pressed', 'true');
      await user.click(button('Pin After rename'));
    });

    it('keeps pins separate across Hub origins', async () => {
      const { sheet, user } = await openMore();
      const button = (name: string) => within(sheet).getByRole('button', { name });
      const original = appHubHttp.baseUrl;
      await user.click(button('All device commands'));
      await user.click(button('Pin InputHdmi1'));
      try {
        await user.click(within(sheet).getAllByRole('button', { name: 'Back' })[0]!);
        appHubHttp.setBaseUrl('http://192.0.2.7:8089');
        await user.click(button('All device commands'));
        expect(button('Pin InputHdmi1')).toHaveAttribute('aria-pressed', 'false');
      } finally {
        appHubHttp.setBaseUrl(original);
      }
      await user.click(within(sheet).getAllByRole('button', { name: 'Back' })[0]!);
      await user.click(button('All device commands'));
      expect(button('Pin InputHdmi1')).toHaveAttribute('aria-pressed', 'true');
      await user.click(button('Pin InputHdmi1'));
    });

    it('searches every command of the devices, grouped by device', async () => {
      const { sheet, sends, user } = await openMore();

      await user.click(within(sheet).getByRole('button', { name: 'All device commands' }));
      await user.type(within(sheet).getByRole('searchbox', { name: 'Search commands' }), 'hdmi');

      expect(within(sheet).getByRole('status')).toHaveTextContent('1 command');
      const group = within(sheet).getByRole('list', { name: receiver.name });
      await user.click(within(group).getByRole('button', { name: /^InputHdmi1/ }));
      expect(sends()).toEqual([{ deviceId: '3001', command: 'InputHdmi1', live: true }]);
    });

    it('keeps the search being typed while the activities and devices change on the Hub (UI_INVENTORY 19.04)', async () => {
      const { sheet, http, push, user } = await openMore();
      await user.click(within(sheet).getByRole('button', { name: 'All device commands' }));
      const search = within(sheet).getByRole('searchbox', { name: 'Search commands' });
      await user.type(search, 'hd');
      const reads = http.get.mock.calls.length;

      push({ configChanged: { type: 'config_changed', files: ['activities'], seq: 2, ts: 2 } });
      push({ configRevisions: { devices: 1 } });
      await vi.waitFor(() => expect(http.get.mock.calls.length).toBe(reads + 2));
      await user.type(search, 'mi');

      expect(screen.getByRole('dialog', { name: 'More keys' })).toBe(sheet);
      expect(search).toHaveValue('hdmi');
      expect(search).toHaveFocus();
      expect(within(sheet).getByRole('status')).toHaveTextContent('1 command');
    });

    it('gives the focus back to the row that opened a page', async () => {
      const { sheet, user } = await openMore();
      const row = within(sheet).getByRole('button', { name: 'Send log' });

      await user.click(row);
      await user.click(within(sheet).getByRole('button', { name: 'Back' }));

      expect(row).toHaveFocus();
    });

    it('logs what was sent, and what the Hub refused', async () => {
      const { sheet, http, user } = await openMore();
      http.post.mockRejectedValueOnce(new Error('IR transmit failed'));

      await user.click(within(await findKeypad()).getByRole('button', { name: 'TV power' }));
      await user.click(within(sheet).getByRole('button', { name: 'Send log' }));

      expect(within(sheet).getByRole('listitem')).toHaveTextContent(
        /TV power → Living Room TV · PowerToggle\s*Not sent: IR transmit failed/,
      );
    });
  });

  it('sends the fixed value of a Home Assistant button', async () => {
    const lounge: Device = {
      id: '3005',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [{ name: 'Input' }],
    };
    const { http, user } = setup({
      devices: [...remoteDevicesFixture, lounge],
      layouts: {
        ok: true,
        layouts: {
          activity_1101: {
            grid: [{ deviceId: '3005', command: 'Input', label: 'HDMI 2', value: 'HDMI 2' }],
          },
        },
      },
    });

    await user.click(within(await findKeypad()).getByRole('button', { name: 'HDMI 2' }));
    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '3005',
      command: 'Input',
      value: 'HDMI 2',
      live: true,
    });
  });

  it('says when the saved buttons cannot be read, and reads them again', async () => {
    const { http, user } = setup({ layouts: new Error('Internal error') });

    // The remote works meanwhile, with its default layout.
    expect(within(await findKeypad()).getByRole('button', { name: 'OK' })).toBeEnabled();
    expect(
      await screen.findByText(
        'Could not read the on-screen buttons of this activity: Internal error',
      ),
    ).toBeInTheDocument();

    http.get.mockResolvedValueOnce({ layouts: {} });
    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(screen.queryByText(/Could not read/)).toBeNull();
  });
});

async function findKeypad(): Promise<HTMLElement> {
  return screen.findByRole('group', { name: 'Keypad' });
}
