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
import type { LayoutButton, RemoteLayouts } from '../../lib/services/remote-layouts';
import type { Device, RemoteSlotMap, UserRole } from '../../lib/services/types';
import { deviceStateOnFixture, deviceStateUnknownFixture } from '../../test/fixtures/deviceState';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import {
  lamp,
  movieActivity,
  radioActivity,
  receiver,
  streamer,
  remoteDevicesFixture,
  setTopBox,
  tv,
} from '../../test/fixtures/remote';
import { activityHarness, activityState } from '../../test/harness/activity-hub.svelte';
import { holdNextCall } from '../../test/mock-hub-http';
import { HOLD_BEAT_MS, REPEAT_DELAY_MS } from './key-press';
import { activityDevices, bindKeys } from './keys';
import { defaultOnScreenKeys } from './layout';
import { defaultGrid } from './layout-edit';
import { legacyDefaultGrid } from './legacy-layout';
import RemoteScreen from './RemoteScreen.svelte';

const stops: (() => void)[] = [];

/** The Remote tab with "Watch a Movie" running on the living room devices. */
function setup({
  layouts = { ok: true, layouts: {} },
  maps = {},
  devices = remoteDevicesFixture,
  admin = true,
  session = { role: admin ? 'admin' : 'user' },
}: {
  /** The Hub's layouts, or the error its read fails with; a save replaces them. */
  layouts?: RemoteLayouts | Error;
  /** The button map of each paired remote, by slot (docs/API.md 7.6). */
  maps?: Record<number, RemoteSlotMap>;
  devices?: Device[];
  admin?: boolean;
  session?: { role: UserRole | null };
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
      hub: harness.hub,
      inventory,
      session,
      noHub: false,
      http: harness.http as unknown as HubHttpClient,
    },
    // The on-screen buttons editor holds unsaved changes against leaving the page.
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
    expect(keypad.queryByRole('button', { name: 'Exit' })).toBeNull();
    const volume = keypad.getByRole('group', { name: 'Vol' });
    expect(within(volume).getByRole('button', { name: 'Volume up' })).toBeEnabled();
    await user.click(keypad.getByRole('tab', { name: 'Other keys' }));
    expect(keypad.getByRole('tabpanel', { name: 'Other keys' })).toBeVisible();
    expect(keypad.queryByRole('button', { name: 'OK' })).toBeNull();
    expect(keypad.getByRole('button', { name: 'Exit' })).toBeEnabled();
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

  describe('on an Expanded window, under the activity bar', () => {
    const edit = () => screen.queryByRole('button', { name: 'Edit on-screen buttons' });

    it.each([840, 1100])('keeps only the heading of its header at %i px', async (width) => {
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

    it('has the whole header just below 840 px', async () => {
      windowWidth(839);
      setup();
      await findKeypad();

      expect(screen.getByRole('button', { name: 'Watch a Movie' })).toBeInTheDocument();
      expect(screen.getByRole('button', { name: 'Turn off' })).toBeInTheDocument();
      expect(edit()).toBeInTheDocument();
    });

    it('gives the focus back to Edit in the header too, once the editor is closed', async () => {
      windowWidth(839);
      const { user } = setup();
      await findKeypad();
      await user.click(edit()!);
      await user.click(await screen.findByRole('button', { name: 'Done' }));
      await vi.waitFor(() => expect(edit()).toHaveFocus());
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

    it('has Edit next to More keys', async () => {
      windowWidth(840);
      setup();
      const more = within(await findKeypad()).getByRole('button', { name: 'More keys' });
      expect(more.nextElementSibling).toBe(edit());
    });

    it('opens and closes the editor from there, and offers it to admins only', async () => {
      windowWidth(1100);
      const { user } = setup();
      await findKeypad();
      expect(edit()).toHaveAttribute('title', 'Edit on-screen buttons');
      await user.click(edit()!);
      const editor = await screen.findByRole('region', { name: 'On-screen buttons' });
      expect(screen.getByRole('heading', { level: 1, name: 'Watch a Movie' })).toBeInTheDocument();
      await user.click(within(editor).getByRole('button', { name: 'Done' }));
      expect(await findKeypad()).toBeInTheDocument();
      await vi.waitFor(() => expect(edit()).toHaveFocus());

      document.body.innerHTML = '';
      for (const stop of stops.splice(0)) stop();
      setup({ admin: false });
      await findKeypad();
      expect(edit()).toBeNull();
    });
  });

  describe('Fix it', () => {
    const fix = () => screen.queryByRole('button', { name: 'Fix it' });
    const supported = {
      ...snapshotFixture,
      hub: { ...snapshotFixture.hub, capabilities: ['activity_help_fix'] },
    };

    it('shows once the Hub has the single fixes, for every role, and opens the sheet', async () => {
      const { push, user } = setup({ admin: false });
      await findKeypad();
      expect(fix()).toBeNull();

      push({ snapshot: supported });
      await user.click(fix()!);
      expect(screen.getByRole('dialog', { name: 'Something not right?' })).toBeInTheDocument();
      expect(screen.queryByRole('button', { name: /^Resend everything/ })).toBeNull();
    });

    it('is next to More keys on an expanded window, and waits while the buttons are edited', async () => {
      windowWidth(1100);
      const { push, user } = setup();
      await findKeypad();
      push({ snapshot: supported });
      const more = within(await findKeypad()).getByRole('button', { name: 'More keys' });
      expect(more.parentElement).toContainElement(fix());

      windowWidth(839);
      document.body.innerHTML = '';
      const narrow = setup();
      await findKeypad();
      narrow.push({ snapshot: supported });
      await user.click(screen.getByRole('button', { name: 'Edit on-screen buttons' }));
      expect(fix()).toBeDisabled();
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

    it('leaves the page while the on-screen buttons are edited', async () => {
      const { push, user } = setup();
      await findKeypad();
      push({ deviceStates: { [tv.id]: { ...deviceStateOnFixture, device: tv.id } } });
      expect(strips()).toHaveLength(1);

      await user.click(screen.getByRole('button', { name: 'Edit on-screen buttons' }));
      expect(strips()).toEqual([]);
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

describe('the on-screen buttons editor', () => {
  beforeEach(async () => {
    await setLocale('en');
    initRemoteLayout().setPreference('standard');
  });

  afterEach(() => {
    for (const stop of stops.splice(0)) stop();
  });

  const tvPower = { deviceId: tv.id, command: 'PowerToggle', label: 'TV power' };
  const mute = { deviceId: receiver.id, command: 'Mute', label: 'MUTE' };
  const toggle = { deviceId: lamp.id, command: 'Toggle', label: 'Lamp' };
  const lampOn = { deviceId: lamp.id, command: 'Toggle', label: 'Light' };
  const gridOf = (...buttons: (LayoutButton | null)[]) => [
    ...buttons,
    ...Array<null>(40 - buttons.length).fill(null),
  ];
  const editor = () => screen.getByRole('region', { name: 'On-screen buttons' });
  // What More keys shows for the activity without a saved layout.
  const defaultKeys = defaultOnScreenKeys(
    bindKeys(activityDevices(movieActivity, remoteDevicesFixture)),
  );
  const defaultLabels = defaultKeys.map((key) => key.label);
  const defaultRows = defaultKeys.map(
    ({ label, binding }) => `${label} ${binding!.device.name} › ${binding!.command.name}`,
  );
  const rows = () =>
    within(within(editor()).getByRole('list', { name: 'On-screen buttons' }))
      .getAllByRole('button', { name: /^(?!More for)/ })
      .map((row) => row.textContent?.replace(/\s+/g, ' ').trim());
  const saved = (http: ReturnType<typeof setup>['http']) =>
    http.post.mock.calls
      .filter(([path]) => path === '/api/ui-remote-layout')
      .map(([, body]) => body);

  async function openEditor(
    layouts: RemoteLayouts,
    admin = true,
    more: Pick<Parameters<typeof setup>[0] & object, 'maps' | 'devices'> = {},
  ) {
    const harness = setup({ layouts, admin, ...more });
    await findKeypad();
    await harness.user.click(screen.getByRole('button', { name: 'Edit on-screen buttons' }));
    await within(editor()).findByRole('button', { name: 'Add a button' });
    return harness;
  }

  it('adds a button, saves it to the Hub with the other layouts, and shows it in the grid', async () => {
    const other = { grid: gridOf(toggle) };
    const { http, user } = await openEditor({
      ok: true,
      layouts: {
        activity_1101: { grid: gridOf(tvPower, { deviceId: '9999', command: 'Power' }) },
        device_3004: other,
      },
    });
    expect(screen.queryByRole('group', { name: 'Keypad' })).toBeNull();
    expect(await within(editor()).findByText(/^1 button was taken out/)).toBeInTheDocument();
    // Cleaned on reading, the layout is saved clean even with nothing else changed.
    expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeEnabled();
    expect(rows()).toEqual(['TV power Living Room TV › PowerToggle']);

    await user.click(within(editor()).getByRole('button', { name: 'Add a button' }));
    const sheet = screen.getByRole('dialog', { name: 'New button' });
    await user.selectOptions(within(sheet).getByLabelText('Target device'), 'Lamp');
    await user.type(within(sheet).getByLabelText('Label'), 'Lamp');
    await user.selectOptions(within(sheet).getByLabelText('Style'), 'Green');
    await user.selectOptions(within(sheet).getByLabelText('Hold to repeat'), 'Always repeat');
    await user.click(within(sheet).getByRole('button', { name: 'Save' }));
    expect(rows()).toEqual(['TV power Living Room TV › PowerToggle', 'Lamp Lamp › Toggle']);

    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
    // The gone button's slot takes the new one; the other layouts go back as they were.
    expect(saved(http)).toEqual([
      {
        ok: true,
        layouts: {
          activity_1101: {
            grid: gridOf(tvPower, { ...toggle, variant: 'accent', holdRepeat: true }),
          },
          device_3004: other,
        },
      },
    ]);

    await user.click(within(editor()).getByRole('button', { name: 'Done' }));
    const onScreen = within(await findKeypad()).getByRole('region', { name: 'On-screen buttons' });
    expect(
      within(onScreen)
        .getAllByRole('button')
        .map((key) => key.textContent),
    ).toEqual(['TV power', 'Lamp']);
  });

  describe('the keypad’s keys', () => {
    const tvWithVolume = {
      ...tv,
      commands: [...tv.commands, { name: 'VolumeUp' }, { name: 'VolumeDown' }],
    };
    const devices = [receiver, streamer, tvWithVolume, lamp];
    const maps = {
      1: {
        activities: {
          [movieActivity.id]: {
            VolumeUp: { action: 'device_cmd', deviceId: tv.id, command: 'VolumeUp' },
          },
        },
      },
    };
    const keys = () => within(editor()).getByRole('list', { name: 'Keypad keys' });
    const keyRow = (name: string) =>
      within(keys())
        .getByRole('button', { name: new RegExp(`^${name}`) })
        .textContent?.replace(/\s+/g, ' ')
        .trim();

    it('says what each key sends and where it comes from: saved, Buttons step, then guess', async () => {
      const legacyGrid = legacyDefaultGrid(activityDevices(movieActivity, devices));
      // The legacy remote's VOL - given to the TV, as Montezumeflex could have done.
      legacyGrid[15] = { deviceId: tv.id, command: 'VolumeDown', label: 'VOL -' };
      await openEditor({ ok: true, layouts: { activity_1101: { grid: legacyGrid } } }, true, {
        devices,
        maps,
      });

      await vi.waitFor(() =>
        expect(keyRow('Volume up')).toBe('Volume up Living Room TV › VolumeUp · Buttons step'),
      );
      expect(keyRow('Volume down')).toBe('Volume down Living Room TV › VolumeDown · changed here');
      expect(keyRow('Mute')).toBe('Mute AV Receiver › Mute · found by name');
      expect(keyRow('Pause')).toBe('Pause No command');
      // Power and the default on-screen buttons are not keys of this list.
      expect(within(keys()).queryByRole('button', { name: /^Power/ })).toBeNull();
      expect(within(keys()).queryByRole('button', { name: /^Input/ })).toBeNull();
    });

    it('changes a key’s device and command, saves it in its slot, and the keypad sends it', async () => {
      const { http, user, sends } = await openEditor({ ok: true, layouts: {} }, true, {
        devices,
      });

      await user.click(within(keys()).getByRole('button', { name: /^Volume down/ }));
      const sheet = screen.getByRole('dialog', { name: 'Key: Volume down' });
      // A key has a caption, but no style or hold of its own on the keypad.
      expect(within(sheet).getByLabelText('Label')).toHaveAttribute('placeholder', 'Volume down');
      expect(within(sheet).queryByLabelText('Style')).toBeNull();
      expect(within(sheet).queryByLabelText('Hold to repeat')).toBeNull();
      expect(within(sheet).getByLabelText('Target device')).toHaveDisplayValue('AV Receiver');
      expect(within(sheet).getByLabelText('Command')).toHaveDisplayValue('VolumeDown');
      await user.selectOptions(within(sheet).getByLabelText('Target device'), 'Living Room TV');
      await user.selectOptions(within(sheet).getByLabelText('Command'), 'VolumeDown');
      await user.click(within(sheet).getByRole('button', { name: 'Save' }));
      expect(keyRow('Volume down')).toBe('Volume down Living Room TV › VolumeDown · changed here');
      // Not an on-screen button: the list keeps the default ones.
      expect(rows()).toEqual(defaultRows);

      await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
      const [layout] = saved(http) as RemoteLayouts[];
      expect(layout?.layouts?.['activity_1101']?.grid?.[15]).toEqual({
        deviceId: tv.id,
        command: 'VolumeDown',
        label: 'VOL -',
        keypadKey: 'volumeDown',
      });

      await user.click(within(editor()).getByRole('button', { name: 'Done' }));
      const keypad = within(await findKeypad());
      await vi.waitFor(async () => {
        await user.click(keypad.getByRole('button', { name: 'Volume down' }));
        expect(sends().at(-1)).toEqual({ deviceId: tv.id, command: 'VolumeDown', live: true });
      });
    });

    it('gives Menu an MQTT device’s command under a caption, which the key shows and sends', async () => {
      const { http, user, sends } = await openEditor({ ok: true, layouts: {} }, true, {
        devices: [...devices, setTopBox],
      });

      await user.click(within(keys()).getByRole('button', { name: /^Menu/ }));
      const sheet = within(screen.getByRole('dialog', { name: 'Key: Menu' }));
      const label = sheet.getByLabelText('Label');
      expect(label).toHaveValue('');
      expect(label).toHaveAccessibleDescription(/^Left empty, the key shows its name and icon/);
      await user.selectOptions(sheet.getByLabelText('Target device'), 'Ziggo Box');
      await user.selectOptions(sheet.getByLabelText('Command'), 'TVGuide');
      // Without a caption, it would show the command's name: it is none of Menu's.
      expect(label).toHaveAttribute('placeholder', 'TVGuide');
      await user.type(label, 'TV guide');
      await user.click(sheet.getByRole('button', { name: 'Save' }));
      expect(keyRow('Menu')).toBe('Menu Ziggo Box › TVGuide · shows “TV guide” · changed here');

      await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
      const [layout] = saved(http) as RemoteLayouts[];
      expect(layout?.layouts?.['activity_1101']?.grid?.[5]).toEqual({
        deviceId: setTopBox.id,
        command: 'TVGuide',
        label: 'TV guide',
        keypadKey: 'menu',
      });

      await user.click(within(editor()).getByRole('button', { name: 'Done' }));
      const keypad = within(await findKeypad());
      expect(keypad.queryByRole('button', { name: 'Menu' })).toBeNull();
      const guide = await keypad.findByRole('button', { name: 'TV guide' });
      await fireEvent.pointerEnter(guide, { pointerType: 'mouse' });
      expect(screen.getByText('TV guide → Ziggo Box · TVGuide')).toBeInTheDocument();
      await user.click(guide);
      expect(sends().at(-1)).toEqual({ deviceId: setTopBox.id, command: 'TVGuide', live: true });
    });

    it('keeps a key’s icon only while it sends one of its commands, and resets its look', async () => {
      const scope = activityDevices(movieActivity, devices);
      const grid = defaultGrid(scope, bindKeys(scope));
      // Home given the box's guide under the legacy caption, which is no caption of the admin's.
      grid[2] = { deviceId: setTopBox.id, command: 'TVGuide', label: 'HOME', keypadKey: 'home' };
      // Back given the box's Home under a caption; Exit the TV's Exit, one of its own commands.
      grid[6] = { deviceId: setTopBox.id, command: 'Home', label: 'Box home', keypadKey: 'back' };
      grid[8] = { deviceId: tv.id, command: 'Exit', label: 'EXIT', keypadKey: 'exit' };
      // Mute under a label the admin typed, though it is the key's own name in English.
      grid[20] = { deviceId: receiver.id, command: 'Mute', label: 'Mute', keypadKey: 'mute' };
      const { user } = setup({
        layouts: { ok: true, layouts: { activity_1101: { grid } } },
        devices: [...devices, setTopBox],
      });
      const keypad = within(await findKeypad());

      const guide = await keypad.findByRole('button', { name: 'TVGuide' });
      expect(guide).toHaveTextContent('TVGuide');
      expect(guide.querySelector('svg')).toBeNull();
      expect(keypad.queryByRole('button', { name: 'Home' })).toBeNull();
      expect(keypad.getByRole('button', { name: 'Box home' })).toHaveTextContent('Box home');
      expect(keypad.queryByRole('button', { name: 'Back' })).toBeNull();
      expect(keypad.getByRole('button', { name: 'Exit' }).querySelector('svg')).not.toBeNull();
      const mute = keypad.getByRole('button', { name: 'Mute' });
      expect(mute).toHaveTextContent('Mute');
      expect(mute.querySelector('svg')).toBeNull();

      await user.click(screen.getByRole('button', { name: 'Edit on-screen buttons' }));
      // The command's name is said once.
      await vi.waitFor(() =>
        expect(keyRow('Home')).toBe('Home Ziggo Box › TVGuide · changed here'),
      );
      expect(keyRow('Back')).toBe('Back Ziggo Box › Home · shows “Box home” · changed here');
      await user.click(within(keys()).getByRole('button', { name: 'More for Home' }));
      await user.click(screen.getByRole('menuitem', { name: 'Reset to default' }));
      expect(keyRow('Home')).toBe('Home Streaming Box › Home · found by name');
      await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
      await user.click(within(editor()).getByRole('button', { name: 'Done' }));

      const home = await within(await findKeypad()).findByRole('button', { name: 'Home' });
      expect(home.querySelector('svg')).not.toBeNull();
    });

    it('leaves a key unsaved when its sheet is saved without a change, so it keeps following the step', async () => {
      const { user } = await openEditor({ ok: true, layouts: {} }, true, { devices, maps });
      await vi.waitFor(() =>
        expect(keyRow('Volume up')).toBe('Volume up Living Room TV › VolumeUp · Buttons step'),
      );

      await user.click(within(keys()).getByRole('button', { name: /^Volume up/ }));
      await user.click(
        within(screen.getByRole('dialog', { name: 'Key: Volume up' })).getByRole('button', {
          name: 'Save',
        }),
      );

      expect(keyRow('Volume up')).toBe('Volume up Living Room TV › VolumeUp · Buttons step');
      expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
    });

    it('leaves a key the step gives another command unsaved when its sheet is saved unchanged', async () => {
      // The remote's Menu sends the TV's Guide: none of Menu's commands.
      const menuToGuide = {
        1: {
          activities: {
            [movieActivity.id]: {
              Menu: { action: 'device_cmd', deviceId: tv.id, command: 'Guide' },
            },
          },
        },
      };
      const { user } = await openEditor({ ok: true, layouts: {} }, true, {
        devices,
        maps: menuToGuide,
      });
      await vi.waitFor(() =>
        expect(keyRow('Menu')).toBe('Menu Living Room TV › Guide · Buttons step'),
      );

      await user.click(within(keys()).getByRole('button', { name: /^Menu/ }));
      const sheet = within(screen.getByRole('dialog', { name: 'Key: Menu' }));
      expect(sheet.getByLabelText('Label')).toHaveValue('');
      await user.click(sheet.getByRole('button', { name: 'Save' }));

      expect(keyRow('Menu')).toBe('Menu Living Room TV › Guide · Buttons step');
      expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
    });

    it('leaves a saved key as it was when its label only had spaces around it', async () => {
      const scope = activityDevices(movieActivity, devices);
      const grid = defaultGrid(scope, bindKeys(scope));
      // As the legacy slot editor could store it.
      grid[15] = {
        deviceId: tv.id,
        command: 'VolumeDown',
        label: ' Softer ',
        keypadKey: 'volumeDown',
      };
      const { user } = await openEditor({ ok: true, layouts: { activity_1101: { grid } } }, true, {
        devices,
      });

      await user.click(within(keys()).getByRole('button', { name: /^Volume down/ }));
      await user.click(
        within(screen.getByRole('dialog', { name: 'Key: Volume down' })).getByRole('button', {
          name: 'Save',
        }),
      );

      expect(keyRow('Volume down')).toBe(
        'Volume down Living Room TV › VolumeDown · shows “Softer” · changed here',
      );
      expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
    });

    it('saves a key given a caption only, and takes the caption off again', async () => {
      const { user } = await openEditor({ ok: true, layouts: {} }, true, { devices, maps });
      await vi.waitFor(() =>
        expect(keyRow('Volume up')).toBe('Volume up Living Room TV › VolumeUp · Buttons step'),
      );
      const edit = async (label: string) => {
        await user.click(within(keys()).getByRole('button', { name: /^Volume up/ }));
        const sheet = within(screen.getByRole('dialog', { name: 'Key: Volume up' }));
        await user.clear(sheet.getByLabelText('Label'));
        if (label) await user.type(sheet.getByLabelText('Label'), label);
        await user.click(sheet.getByRole('button', { name: 'Save' }));
      };

      await edit('Louder');
      expect(keyRow('Volume up')).toBe(
        'Volume up Living Room TV › VolumeUp · shows “Louder” · changed here',
      );
      await edit('');
      expect(keyRow('Volume up')).toBe('Volume up Living Room TV › VolumeUp · changed here');
    });

    it('clears a saved key whose device is gone on reading, so it has nothing to reset', async () => {
      const scope = activityDevices(movieActivity, devices);
      const grid = defaultGrid(scope, bindKeys(scope));
      grid[15] = {
        deviceId: '9999',
        command: 'VolumeDown',
        label: 'VOL -',
        keypadKey: 'volumeDown',
      };
      const { user } = await openEditor({ ok: true, layouts: { activity_1101: { grid } } }, true, {
        devices,
      });

      expect(await within(editor()).findByText(/^1 button was taken out/)).toBeInTheDocument();
      expect(keyRow('Volume down')).toBe('Volume down AV Receiver › VolumeDown · found by name');
      await user.click(within(keys()).getByRole('button', { name: 'More for Volume down' }));
      expect(screen.getByRole('menuitem', { name: 'Reset to default' })).toBeDisabled();
    });

    it('gives a changed key its default back, and saves no layout when all is default', async () => {
      const scope = activityDevices(movieActivity, devices);
      const grid = defaultGrid(scope, bindKeys(scope));
      grid[15] = {
        deviceId: tv.id,
        command: 'VolumeDown',
        label: 'VOL -',
        keypadKey: 'volumeDown',
      };
      const { http, user } = await openEditor(
        { ok: true, layouts: { activity_1101: { grid } } },
        true,
        { devices },
      );
      const reset = async (name: string) => {
        await user.click(within(keys()).getByRole('button', { name: `More for ${name}` }));
        return screen.getByRole('menuitem', { name: 'Reset to default' });
      };

      // A key that is not changed has nothing to reset.
      expect(await reset('Volume up')).toBeDisabled();
      await user.keyboard('{Escape}');
      await user.click(await reset('Volume down'));
      expect(keyRow('Volume down')).toBe('Volume down AV Receiver › VolumeDown · found by name');
      await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));

      expect(saved(http)).toEqual([{ ok: true, layouts: {} }]);
    });
  });

  it('moves and removes buttons around the keypad’s keys, and takes the Hub’s back', async () => {
    // Mute is a key of the keypad: unlisted, it keeps its slot.
    const { http, user } = await openEditor({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(tvPower, mute, toggle) } },
    });
    expect(rows()).toEqual(['TV power Living Room TV › PowerToggle', 'Lamp Lamp › Toggle']);
    const action = async (name: string, item: string) => {
      await user.click(within(editor()).getByRole('button', { name: `More for ${name}` }));
      await user.click(screen.getByRole('menuitem', { name: item }));
    };

    await action('Lamp', 'Move up');
    expect(rows()).toEqual(['Lamp Lamp › Toggle', 'TV power Living Room TV › PowerToggle']);
    await user.click(within(editor()).getByRole('button', { name: 'Take the Hub’s back' }));
    expect(await within(editor()).findByText(/^TV power/)).toBeInTheDocument();
    expect(rows()).toEqual(['TV power Living Room TV › PowerToggle', 'Lamp Lamp › Toggle']);

    await action('Lamp', 'Move up');
    await action('TV power', 'Remove');
    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
    expect(saved(http)).toEqual([
      { ok: true, layouts: { activity_1101: { grid: gridOf(toggle, mute, null) } } },
    ]);
  });

  it('edits a button in its slot, and goes back to the default layout', async () => {
    const { http, user } = await openEditor({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(toggle, tvPower) } },
    });

    expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
    await user.click(within(editor()).getByRole('button', { name: /^TV power/ }));
    const sheet = screen.getByRole('dialog', { name: 'Edit button' });
    expect(within(sheet).getByLabelText('Hold to repeat')).toHaveDisplayValue(
      'As the command says (one press)',
    );
    // Guide has a key of its own: without a name of the user's, the button would not show.
    await user.clear(within(sheet).getByLabelText('Label'));
    await user.selectOptions(within(sheet).getByLabelText('Command'), 'Guide');
    expect(within(sheet).getByText(/^The keypad already has this key/)).toBeInTheDocument();
    await user.selectOptions(within(sheet).getByLabelText('Target device'), 'AV Receiver');
    await user.selectOptions(within(sheet).getByLabelText('Command'), 'InputHdmi1');
    expect(within(sheet).queryByText(/^The keypad already has this key/)).toBeNull();
    await user.click(within(sheet).getByRole('button', { name: 'Save' }));
    expect(rows()).toEqual(['Lamp Lamp › Toggle', 'InputHdmi1 AV Receiver › InputHdmi1']);

    // The default is no layout at all: the remote follows the activity's devices again.
    await user.click(within(editor()).getByRole('button', { name: 'Back to the default' }));
    expect(rows()).toEqual(defaultRows);
    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
    expect(saved(http)).toEqual([{ ok: true, layouts: {} }]);
  });

  it('lists what More keys shows when nothing is saved, and keeps it so after a save', async () => {
    const { http, user } = await openEditor({ ok: true, layouts: {} });
    expect(rows()).toEqual(defaultRows);
    expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();

    await user.click(
      within(editor()).getByRole('button', { name: `More for ${defaultLabels[1]}` }),
    );
    await user.click(screen.getByRole('menuitem', { name: 'Move up' }));
    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
    // The legacy default's keypad keys stay in the grid for the legacy remotes, unlisted.
    const [{ layouts }] = saved(http) as [{ layouts: { activity_1101: { grid: unknown[] } } }];
    expect(layouts.activity_1101.grid[0]).toMatchObject({ label: 'PWR' });

    await user.click(within(editor()).getByRole('button', { name: 'Done' }));
    const onScreen = within(await findKeypad()).getByRole('region', { name: 'On-screen buttons' });
    expect(
      within(onScreen)
        .getAllByRole('button')
        .map((key) => key.textContent),
    ).toEqual([defaultLabels[1], defaultLabels[0], ...defaultLabels.slice(2)]);
  });

  it('leaves Replay and Skip out of the list in the split layout, and in the saved grid', async () => {
    initRemoteLayout().setPreference('split');
    const bindings = bindKeys(activityDevices(movieActivity, remoteDevicesFixture));
    const split = defaultOnScreenKeys(bindings, true);
    const { http, user } = await openEditor({ ok: true, layouts: {} });
    // Playback has them in the split layout.
    expect(rows()).toEqual(
      split.map(
        ({ label, binding }) => `${label} ${binding!.device.name} › ${binding!.command.name}`,
      ),
    );
    const playback = defaultLabels.filter((label) => !split.some((key) => key.label === label));
    expect(playback).toContain('Replay');

    await user.click(within(editor()).getByRole('button', { name: 'Add a button' }));
    const sheet = screen.getByRole('dialog', { name: 'New button' });
    await user.selectOptions(within(sheet).getByLabelText('Target device'), 'Lamp');
    await user.click(within(sheet).getByRole('button', { name: 'Save' }));
    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));

    // The layout on the Hub is every remote's: the other layout keeps Replay and Skip.
    const [{ layouts }] = saved(http) as [{ layouts: { activity_1101: { grid: LayoutButton[] } } }];
    const labels = layouts.activity_1101.grid.flatMap((cell) => cell?.label ?? []);
    expect(labels).toEqual(expect.arrayContaining(playback));
    expect(layouts.activity_1101.grid.some((cell) => cell?.command === 'Toggle')).toBe(true);
  });

  describe('a layout changed elsewhere', () => {
    const mine = { ok: true, layouts: { activity_1101: { grid: gridOf(tvPower, toggle) } } };
    const theirs = {
      ok: true,
      layouts: { activity_1101: { grid: gridOf(mute, tvPower, lampOn) } },
    };
    const notice = () => within(editor()).queryByText(/^These buttons were changed elsewhere/);
    const question = () =>
      screen.findByRole('alertdialog', { name: 'Replace the change made elsewhere?' });

    /** The editor with "Lamp" removed, and another client's save, named by the Hub or not. */
    async function changedWhileEditing(named: boolean) {
      const harness = await openEditor(mine);
      await harness.user.click(within(editor()).getByRole('button', { name: 'More for Lamp' }));
      await harness.user.click(screen.getByRole('menuitem', { name: 'Remove' }));
      harness.store(theirs);
      if (named) {
        harness.push({
          configChanged: { type: 'config_changed', files: ['remote_layouts'], seq: 2, ts: 2 },
        });
        await vi.waitFor(() => expect(notice()).toBeInTheDocument());
      }
      return harness;
    }

    it('says so before Save, and Reload takes the Hub’s', async () => {
      const { http, user } = await changedWhileEditing(true);
      expect(rows()).toEqual(['TV power Living Room TV › PowerToggle']);

      await user.click(within(editor()).getByRole('button', { name: 'Reload' }));
      await vi.waitFor(() => expect(notice()).toBeNull());
      expect(rows()).toHaveLength(2);
      expect(within(editor()).getByRole('button', { name: 'Save to the Hub' })).toBeDisabled();
      expect(saved(http)).toEqual([]);
    });

    // An older Hub names nothing: the save finds out by itself (docs/API.md 10.10).
    it.each([
      ['a Hub that names the file', true],
      ['an older Hub', false],
    ])('asks before Save replaces it, on %s', async (_hub, named) => {
      const { http, user } = await changedWhileEditing(named);
      expect(notice() !== null).toBe(named);
      const save = within(editor()).getByRole('button', { name: 'Save to the Hub' });

      await user.click(save);
      await user.click(within(await question()).getByRole('button', { name: 'Keep editing' }));
      expect(saved(http)).toEqual([]);
      expect(rows()).toEqual(['TV power Living Room TV › PowerToggle']);
      await vi.waitFor(() => expect(notice()).toBeInTheDocument());

      await user.click(save);
      await user.click(within(await question()).getByRole('button', { name: 'Replace' }));
      await vi.waitFor(() =>
        expect(saved(http)).toEqual([
          { ok: true, layouts: { activity_1101: { grid: gridOf(tvPower) } } },
        ]),
      );
      await vi.waitFor(() => expect(notice()).toBeNull());
    });
  });

  it('says More keys shows the default buttons once none is left', async () => {
    const { user } = await openEditor({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(tvPower) } },
    });
    await user.click(within(editor()).getByRole('button', { name: 'More for TV power' }));
    await user.click(screen.getByRole('menuitem', { name: 'Remove' }));

    expect(
      within(editor()).getByText(
        `None listed: More keys shows the default ones, ${defaultLabels.join(', ')}, until one is added.`,
      ),
    ).toBeInTheDocument();
  });

  it('keeps an edit made while the Hub saves as unsaved, and keeps Power off meanwhile', async () => {
    const { http, user } = await openEditor({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(tvPower, toggle) } },
    });
    expect(screen.getByRole('button', { name: 'Turn off' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Watch a Movie' })).toBeDisabled();
    const answer = holdNextCall(http.post);

    await user.click(within(editor()).getByRole('button', { name: 'More for Lamp' }));
    await user.click(screen.getByRole('menuitem', { name: 'Move up' }));
    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
    // The Hub has the layout and has not answered yet.
    await vi.waitFor(() => expect(saved(http)).toHaveLength(1));
    await user.click(within(editor()).getByRole('button', { name: 'More for TV power' }));
    await user.click(screen.getByRole('menuitem', { name: 'Remove' }));
    answer();

    // Once it answers, the removal is still to save: Take the Hub's back is on again.
    const restore = within(editor()).getByRole('button', { name: 'Take the Hub’s back' });
    await vi.waitFor(() => expect(restore).toBeEnabled());
    expect(saved(http)[0]).toEqual({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(toggle, tvPower) } },
    });
    expect(rows()).toEqual(['Lamp Lamp › Toggle']);
  });

  it('keeps Done off while the Hub saves, then closes without asking', async () => {
    const { http, router, user } = await openEditor({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(tvPower, toggle) } },
    });
    const answer = holdNextCall(http.post);

    await user.click(within(editor()).getByRole('button', { name: 'More for Lamp' }));
    await user.click(screen.getByRole('menuitem', { name: 'Move up' }));
    await user.click(within(editor()).getByRole('button', { name: 'Save to the Hub' }));
    await vi.waitFor(() => expect(saved(http)).toHaveLength(1));
    // The changes are on their way: Done would offer to discard them.
    const done = within(editor()).getByRole('button', { name: 'Done' });
    expect(done).toBeDisabled();
    // Leaving the page waits for the save.
    expect(router.saving).toBe(true);

    answer();
    await vi.waitFor(() => expect(done).toBeEnabled());
    expect(router.saving).toBe(false);
    await user.click(done);
    expect(screen.queryByRole('alertdialog', { name: 'Discard changes?' })).toBeNull();
    expect(await findKeypad()).toBeInTheDocument();
  });

  it('asks before leaving unsaved changes, and offers no editing to the user role', async () => {
    const { user } = await openEditor({
      ok: true,
      layouts: { activity_1101: { grid: gridOf(tvPower) } },
    });
    await user.click(within(editor()).getByRole('button', { name: /^More for TV power/ }));
    await user.click(screen.getByRole('menuitem', { name: 'Remove' }));

    await user.click(within(editor()).getByRole('button', { name: 'Done' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Discard changes?' });
    await user.click(within(dialog).getByRole('button', { name: 'Keep editing' }));
    expect(editor()).toBeInTheDocument();
    await user.click(within(editor()).getByRole('button', { name: 'Done' }));
    await user.click(
      within(screen.getByRole('alertdialog', { name: 'Discard changes?' })).getByRole('button', {
        name: 'Discard',
      }),
    );
    expect(await findKeypad()).toBeInTheDocument();

    document.body.innerHTML = '';
    for (const stop of stops.splice(0)) stop();
    setup({ admin: false });
    await findKeypad();
    expect(screen.queryByRole('button', { name: 'Edit on-screen buttons' })).toBeNull();
  });

  it('offers editing once the session says it is an admin’s, after the remote opened', async () => {
    const session = $state<{ role: UserRole | null }>({ role: null });
    setup({ session });
    await findKeypad();
    expect(screen.queryByRole('button', { name: 'Edit on-screen buttons' })).toBeNull();

    session.role = 'admin';
    expect(await screen.findByRole('button', { name: 'Edit on-screen buttons' })).toBeEnabled();
    session.role = 'user';
    await vi.waitFor(() =>
      expect(screen.queryByRole('button', { name: 'Edit on-screen buttons' })).toBeNull(),
    );
  });
});
