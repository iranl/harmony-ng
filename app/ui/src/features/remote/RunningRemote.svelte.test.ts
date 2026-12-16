import { fireEvent, render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { initRemoteLayout, createRemoteLayoutStore } from '../../lib/design/remote-layout.svelte';
import { appStorage } from '../../lib/services/storage';
import AppSettingsScreen from '../settings/AppSettingsScreen.svelte';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import { InventoryStore, type InventoryHttp } from '../../lib/services/inventory.svelte';
import type { RemoteLayouts } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import {
  movieActivity,
  radioActivity,
  receiver,
  streamer,
  remoteDevicesFixture,
} from '../../test/fixtures/remote';
import { activityHarness, activityState } from '../../test/harness/activity-hub.svelte';
import { HOLD_BEAT_MS, REPEAT_DELAY_MS } from './key-press';
import RemoteScreen from './RemoteScreen.svelte';

const stops: (() => void)[] = [];

/** The Remote tab with "Watch a Movie" running on the living room devices. */
function setup({
  layouts = { ok: true, layouts: {} },
  devices = remoteDevicesFixture,
}: {
  /** The Hub's layouts, or the error its read fails with. */
  layouts?: RemoteLayouts | Error;
  devices?: Device[];
} = {}) {
  const harness = activityHarness({ state: activityState(movieActivity.id, 2) });
  stops.push(harness.stop);
  harness.http.get.mockImplementation(async (path: string) => {
    if (path === '/api/inventory') return { devices: structuredClone(devices) };
    if (path === '/api/ui-remote-layout') {
      if (layouts instanceof Error) throw layouts;
      return structuredClone(layouts);
    }
    return { activities: [movieActivity, radioActivity], currentId: movieActivity.id, state: 2 };
  });
  const inventory = new InventoryStore(harness.http as unknown as InventoryHttp, harness.hub);
  render(RemoteScreen, {
    control: harness.control,
    inventory,
    admin: true,
    noHub: false,
    http: harness.http as unknown as HubHttpClient,
  });
  const sends = () =>
    harness.http.post.mock.calls
      .filter(([path]) => path === '/api/ir-send')
      .map(([, body]) => body as { command: string; action?: string });
  return { ...harness, sends, user: userEvent.setup() };
}

describe('RunningRemote', () => {
  beforeEach(async () => {
    initRemoteLayout().setPreference('standard');
    await setLocale('en');
  });

  afterEach(() => {
    vi.useRealTimers();
    for (const stop of stops.splice(0)) stop();
  });

  it('remembers the layout from App settings and keeps volume, mute and Exit on both pages', async () => {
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
    expect(keypad.getByRole('button', { name: 'Exit' })).toBeEnabled();
    expect(keypad.queryByRole('button', { name: 'Menu' })).toBeNull();
    expect(keypad.queryByRole('button', { name: 'Page up' })).toBeNull();
    expect(keypad.queryByRole('button', { name: 'Page down' })).toBeNull();
    const volume = keypad.getByRole('group', { name: 'Vol' });
    expect(within(volume).getByRole('button', { name: 'Volume up' })).toBeEnabled();
    await user.click(keypad.getByRole('tab', { name: 'Playback' }));
    expect(keypad.getByRole('tabpanel', { name: 'Playback' })).toBeVisible();
    expect(keypad.getByRole('button', { name: 'Exit' })).toBeEnabled();
    expect(within(volume).getByRole('button', { name: 'Volume down' })).toBeEnabled();
    await user.click(within(volume).getByRole('button', { name: 'Mute' }));
    expect(sends().at(-1)?.command).toBe('Mute');
    await user.click(keypad.getByRole('button', { name: 'More keys' }));
    const more = within(screen.getByRole('dialog', { name: 'More keys' }));
    expect(more.getByRole('button', { name: 'Menu' })).toBeEnabled();
    expect(more.queryByRole('button', { name: 'Replay' })).toBeNull();
  });

  it('falls back to standard for an invalid stored value', () => {
    appStorage().set('remote-layout', 'unknown');
    expect(createRemoteLayoutStore(appStorage()).preference).toBe('standard');
  });

  it('uses Menu in place of Home when only Menu is bound', async () => {
    initRemoteLayout().setPreference('split');
    setup({ devices: [{ ...streamer, commands: ['Menu'] }] });
    const keypad = within(await findKeypad());
    expect(keypad.getByRole('button', { name: 'Menu' })).toBeEnabled();
    expect(keypad.queryByRole('button', { name: 'Home' })).toBeNull();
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
      if (layout === 'split')
        expect(within(keypad).getByRole('button', { name: 'Page up' })).toBeEnabled();
      await fireEvent.keyDown(keypad, { key: 'PageDown' });
      await fireEvent.keyUp(keypad, { key: 'PageDown' });
      await user.click(within(keypad).getByRole('button', { name: 'More keys' }));
      const more = within(screen.getByRole('dialog', { name: 'More keys' }));
      await user.click(more.getByRole('button', { name: 'Page up' }));
      await user.click(more.getByRole('button', { name: 'Page down' }));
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
    expect(stage).toHaveAccessibleName('Playback');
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
    await user.click(keypad.getByRole('tab', { name: 'Playback' }));
    expect(ok).not.toBeInTheDocument();
    await fireEvent.touchEnd(ok, { changedTouches: [first] });
    const stage = keypad.getByRole('tabpanel', { name: 'Playback' });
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
    expect(stage).toHaveAccessibleName('Playback');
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
    expect(stage).toHaveAccessibleName('Playback');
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
    expect(within(keypad).getByRole('tab', { name: 'Playback' })).toHaveAttribute(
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

  it('sends a key when it is let go, and says what it sent', async () => {
    const { sends, user } = setup();

    await user.click(await within(await findKeypad()).findByRole('button', { name: 'OK' }));

    expect(sends()).toEqual([{ deviceId: '3002', command: 'Select', live: true }]);
    expect(screen.getByRole('status')).toHaveTextContent('OK → Streaming Box · Select');
  });

  it('shows a key no device has, inactive', async () => {
    setup();

    expect(await within(await findKeypad()).findByRole('button', { name: 'Pause' })).toBeDisabled();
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

  describe('More keys', () => {
    async function openMore() {
      const harness = setup({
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

    it('lists the saved on-screen buttons, without those whose device is gone', async () => {
      const { sheet } = await openMore();
      const onScreen = within(sheet).getByRole('region', { name: 'On-screen buttons' });

      expect(
        (await within(onScreen).findAllByRole('button')).map((key) => key.textContent),
      ).toEqual(['TV power']);
    });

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

    it('searches every command of the devices, grouped by device', async () => {
      const { sheet, sends, user } = await openMore();

      await user.click(within(sheet).getByRole('button', { name: 'All device commands' }));
      await user.type(within(sheet).getByRole('searchbox', { name: 'Search commands' }), 'hdmi');

      expect(within(sheet).getByRole('status')).toHaveTextContent('1 command');
      const group = within(sheet).getByRole('list', { name: receiver.name });
      await user.click(within(group).getByRole('button', { name: /InputHdmi1/ }));
      expect(sends()).toEqual([{ deviceId: '3001', command: 'InputHdmi1', live: true }]);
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

      await user.click(within(sheet).getByRole('button', { name: 'TV power' }));
      await user.click(within(sheet).getByRole('button', { name: 'Send log' }));

      expect(within(sheet).getByRole('listitem')).toHaveTextContent(
        /TV power → Living Room TV · PowerToggle\s*Not sent: IR transmit failed/,
      );
    });
  });

  it('says when the saved buttons cannot be read, and reads them again', async () => {
    const { http, user } = setup({ layouts: new Error('Internal error') });

    await user.click(within(await findKeypad()).getByRole('button', { name: 'More keys' }));
    const sheet = screen.getByRole('dialog', { name: 'More keys' });
    expect(
      await within(sheet).findByText(
        'Could not read the on-screen buttons of this activity: Internal error',
      ),
    ).toBeInTheDocument();

    http.get.mockResolvedValueOnce({ layouts: {} });
    await user.click(within(sheet).getByRole('button', { name: 'Retry' }));
    expect(within(sheet).queryByText(/Could not read/)).toBeNull();
  });
});

async function findKeypad(): Promise<HTMLElement> {
  return screen.findByRole('group', { name: 'Keypad' });
}
