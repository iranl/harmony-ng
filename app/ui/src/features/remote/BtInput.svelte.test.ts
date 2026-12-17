import { fireEvent, render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { KeyValueStorage } from '../../lib/services/storage';
import type { BtStatusEvent } from '../../lib/services/types';
import { btAckFixture, btRefusedFixture, btSocket } from '../../test/fixtures/btAck';
import { btStatusFixture } from '../../test/fixtures/btStatus';
import { memoryStore } from '../../test/memory-storage';
import { mockHubHttp } from '../../test/mock-hub-http';
import { streamer } from '../../test/fixtures/remote';
import { CommandSender } from '../devices/command-sender.svelte';
import BtInput from './BtInput.svelte';
import { REPEAT_DELAY_MS } from './key-press';

const host = 'AA:BB:CC:DD:EE:01';

function setup(
  mode: 'keyboard' | 'touchpad',
  answer?: Parameters<typeof btSocket>[0],
  storage: KeyValueStorage = memoryStore(),
  status: BtStatusEvent | null = null,
  device = streamer,
) {
  const ws = btSocket(answer, status);
  const http = mockHubHttp(
    async () => ({}),
    async () => ({ ok: true }),
  );
  const sender = new CommandSender(http, { show: vi.fn() });
  const view = render(BtInput, { mode, device, sender, ws, storage });
  /** What went out, as `action payload`. */
  const sent = () =>
    ws.sendAction.mock.calls.map(([action, payload]): Record<string, unknown> => ({
      action,
      ...payload,
    }));
  return { ws, http, sender, sent, view, user: userEvent.setup() };
}

const keyboard = () => screen.getByRole('group', { name: 'Keyboard' });

/** The fixture's status, the streamer's host connected or not, with these pages. */
function hostStatus(
  connected: boolean,
  pages = ['keyboard', 'media', 'mouse'],
  profile = 'keyboard',
): BtStatusEvent {
  return {
    ...btStatusFixture,
    hosts: btStatusFixture.hosts.map((each) =>
      each.addr === host ? { ...each, connected, pages, profile } : each,
    ),
  };
}

describe('BtInput, keyboard', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  afterEach(() => {
    vi.useRealTimers();
    appSnackbar().clear();
  });

  it('names the target and lets every key go there', async () => {
    const { sent, user } = setup('keyboard');

    expect(screen.getByText('Target: Streaming Box')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Release all' }));

    expect(sent()).toEqual([
      { action: 'bt_key', key: 'release_all', keyAction: 'tap', target: host },
    ]);
    expect(screen.getByText('Every key let go on Streaming Box')).toBeInTheDocument();
  });

  it('says whether the target host is connected', async () => {
    setup('keyboard', undefined, memoryStore(), hostStatus(false));
    expect(screen.getByText('not connected')).toBeInTheDocument();
  });

  it('says the host is connected once the Hub reports it', async () => {
    setup('keyboard', undefined, memoryStore(), hostStatus(true));
    expect(screen.getByText('connected')).toBeInTheDocument();
  });

  it('reads the Hub’s default host for a device with no link, and types there', async () => {
    const { sent, user } = setup('keyboard', undefined, memoryStore(), btStatusFixture, {
      ...streamer,
      bdaddr: undefined,
    });
    expect(screen.getByText('connected')).toBeInTheDocument();

    await user.type(screen.getByRole('textbox', { name: 'Text to type' }), 'hello{Enter}');
    expect(sent()).toEqual([{ action: 'bt_text', text: 'hello' }]);
  });

  it('says a host without the keyboard page takes no letters, and keeps a text', async () => {
    const { sent, user } = setup('keyboard', undefined, memoryStore(), hostStatus(true, ['media']));
    expect(
      screen.getByText(
        'The host of Streaming Box has no keyboard page: it takes no letters and no text, only the keys that have a media key.',
      ),
    ).toBeInTheDocument();

    const box = screen.getByRole('textbox', { name: 'Text to type' });
    await user.type(box, 'hello{Enter}');
    expect(sent()).toEqual([]);
    expect(box).toHaveValue('hello');
    expect(
      screen.getByText(
        'Not sent: the host of Streaming Box has no keyboard page. The text stays here.',
      ),
    ).toBeInTheDocument();
  });

  it('says a PS3 host takes only its BD Remote keys, and types only a text of digits', async () => {
    const { sent, user } = setup('keyboard', undefined, memoryStore(), hostStatus(true, [], 'ps3'));
    expect(
      screen.getByText(
        'The host of Streaming Box is a PlayStation 3: it takes only the keys of its BD Remote (digits, arrows, Enter, Back, Menu), and no letters.',
      ),
    ).toBeInTheDocument();

    const box = screen.getByRole('textbox', { name: 'Text to type' });
    await user.type(box, '1234{Enter}');
    expect(sent()).toEqual([{ action: 'bt_text', text: '1234', target: host }]);

    await user.type(box, '12a{Enter}');
    expect(sent()).toHaveLength(1);
    expect(box).toHaveValue('12a');
    expect(
      screen.getByText(
        'Not sent: the host of Streaming Box is a PlayStation 3, which takes only the digits of a text. The text stays here.',
      ),
    ).toBeInTheDocument();
  });

  it('taps the keys of every block on the host, and says the last one', async () => {
    const { sent, user } = setup('keyboard');

    await user.click(within(keyboard()).getByRole('button', { name: 'F5' }));
    await user.click(within(keyboard()).getByRole('button', { name: 'Page down' }));
    await user.click(within(keyboard()).getByRole('button', { name: 'Home' }));
    // Android's Home, in the navigation block, has the same name as the keyboard's.
    for (const name of ['Up', 'OK', 'Back', 'Home', 'Menu']) {
      const keys = screen.getAllByRole('button', { name });
      const outside = keys.filter((key) => !keyboard().contains(key));
      expect(outside).toHaveLength(1);
      await user.click(outside[0]!);
    }
    const media = [
      'Previous track',
      'Rewind',
      'Play/pause',
      'Fast forward',
      'Next track',
      'Volume down',
      'Mute',
      'Volume up',
    ];
    for (const name of media) await user.click(screen.getByRole('button', { name }));

    expect(sent().map(({ key, keyAction }) => `${key} ${keyAction}`)).toEqual([
      'f5 tap',
      'pagedown tap',
      'keyboardhome tap',
      ...['up', 'select', 'back', 'home', 'menu'].map((key) => `${key} tap`),
      ...['prev', 'rewind', 'play_pause', 'fastforward', 'next', 'vol_down', 'mute', 'vol_up'].map(
        (key) => `${key} tap`,
      ),
    ]);
    expect(screen.getByText('Volume up → Streaming Box')).toBeInTheDocument();
  });

  it('applies the modifiers to the next key only', async () => {
    const { sent, user } = setup('keyboard');
    const ctrl = within(keyboard()).getByRole('button', { name: 'Ctrl' });

    await user.click(ctrl);
    await user.click(within(keyboard()).getByRole('button', { name: 'Shift' }));
    expect(ctrl).toHaveAttribute('aria-pressed', 'true');
    await user.click(within(keyboard()).getByRole('button', { name: 'Ctrl+Shift+T' }));
    await user.click(within(keyboard()).getByRole('button', { name: 'T' }));
    // A modifier pressed twice is off again.
    await user.click(ctrl);
    await user.click(ctrl);
    await user.click(within(keyboard()).getByRole('button', { name: 'A' }));

    expect(sent().map(({ key }) => key)).toEqual(['ctrl+shift+t', 't', 'a']);
    expect(ctrl).toHaveAttribute('aria-pressed', 'false');
  });

  it('keeps the modifiers for the next keyboard key over a media or navigation key', async () => {
    const { sent, user } = setup('keyboard');
    const ctrl = within(keyboard()).getByRole('button', { name: 'Ctrl' });

    await user.click(ctrl);
    // The Hub sends these as consumer keys, which carry no modifier.
    await user.click(screen.getByRole('button', { name: 'Mute' }));
    await user.click(screen.getByRole('button', { name: 'Back' }));
    expect(screen.getByText('Back → Streaming Box')).toBeInTheDocument();
    expect(ctrl).toHaveAttribute('aria-pressed', 'true');
    await user.click(within(keyboard()).getByRole('button', { name: 'Ctrl+A' }));

    expect(sent().map(({ key }) => key)).toEqual(['mute', 'back', 'ctrl+a']);
  });

  it('holds a key down while it is held, the host repeating it', async () => {
    const { sent } = setup('keyboard');
    const backspace = within(keyboard()).getByRole('button', { name: 'Backspace' });
    vi.useFakeTimers();

    await fireEvent.pointerDown(backspace, { button: 0 });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + 1000);
    await fireEvent.pointerUp(backspace, { button: 0 });
    await vi.advanceTimersByTimeAsync(0);

    expect(sent().map(({ key, keyAction }) => `${key} ${keyAction}`)).toEqual([
      'backspace down',
      'backspace up',
    ]);
  });

  it('keeps a held modified key whole: the modifiers let go with its release', async () => {
    const { sent, user } = setup('keyboard');
    await user.click(within(keyboard()).getByRole('button', { name: 'Shift' }));
    const key = within(keyboard()).getByRole('button', { name: 'Shift+Del' });
    vi.useFakeTimers();

    await fireEvent.pointerDown(key, { button: 0 });
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    await fireEvent.pointerUp(key, { button: 0 });
    await vi.advanceTimersByTimeAsync(0);

    expect(sent().map(({ key, keyAction }) => `${key} ${keyAction}`)).toEqual([
      'shift+delete down',
      'shift+delete up',
    ]);
    expect(within(keyboard()).getByRole('button', { name: 'Shift' })).toHaveAttribute(
      'aria-pressed',
      'false',
    );
  });

  it('falls back to the device’s own command when the key cannot go over Bluetooth', async () => {
    const { http, user } = setup('keyboard', async (action) => btRefusedFixture(action));

    await user.click(screen.getByRole('button', { name: 'Back' }));

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: streamer.id,
      command: 'Back',
      live: true,
    });
    // Said once: the key's line is its command's.
    expect(screen.getAllByText('Back → Streaming Box · Back')).toHaveLength(1);
  });

  it('says what went out last, from the keys or from the device’s sender, a repeat included', async () => {
    const { sender, user } = setup('keyboard');
    const line = () => screen.getByText(/→|^Sent /);

    await sender.send(streamer, { name: 'PlayPause' });
    expect(line()).toHaveTextContent('Sent PlayPause to Streaming Box');
    await user.click(screen.getByRole('button', { name: 'Back' }));
    expect(line()).toHaveTextContent('Back → Streaming Box');
    // The same command again: its line comes back, though its text did not change.
    await sender.send(streamer, { name: 'PlayPause' });
    expect(line()).toHaveTextContent('Sent PlayPause to Streaming Box');
    await user.click(screen.getByRole('button', { name: 'Back' }));
    expect(line()).toHaveTextContent('Back → Streaming Box');
  });

  it('says why a key with nothing to fall back to was not sent', async () => {
    const { http, user } = setup('keyboard', async (action) => btRefusedFixture(action));

    await user.click(within(keyboard()).getByRole('button', { name: 'Q' }));

    expect(http.post).not.toHaveBeenCalled();
    expect(appSnackbar().current?.message).toBe('Q not sent: Bluetooth stack not running');
  });

  describe('text', () => {
    it('types the text on the host, then empties the box', async () => {
      const { sent, user } = setup('keyboard');
      const box = screen.getByRole('textbox', { name: 'Text to type' });

      await user.type(box, 'hello world');
      await user.click(screen.getByRole('button', { name: 'Send' }));

      expect(sent()).toEqual([{ action: 'bt_text', text: 'hello world', target: host }]);
      expect(box).toHaveValue('');
      expect(screen.getByText('Typed on Streaming Box')).toBeInTheDocument();
    });

    it('sends with Enter, keeps what was typed while it was on its way, and Clear empties it', async () => {
      let answer: () => void = () => undefined;
      const { sent, user } = setup(
        'keyboard',
        (action) => new Promise((resolve) => (answer = () => resolve(btAckFixture(action)))),
      );
      const box = screen.getByRole('textbox', { name: 'Text to type' });

      await user.type(box, 'abc{Enter}');
      await user.type(box, 'd');
      answer();
      await vi.waitFor(() => expect(screen.getByText('Typed on Streaming Box')).toBeVisible());

      expect(sent().map(({ text }) => text)).toEqual(['abc']);
      expect(box).toHaveValue('abcd');
      await user.click(screen.getByRole('button', { name: 'Clear' }));
      expect(box).toHaveValue('');
      expect(screen.getByRole('button', { name: 'Send' })).toBeDisabled();
    });

    it('keeps the text and says why when it was not sent', async () => {
      const { user } = setup('keyboard', async (action) => btRefusedFixture(action));
      const box = screen.getByRole('textbox', { name: 'Text to type' });

      await user.type(box, 'hello{Enter}');

      await vi.waitFor(() =>
        expect(appSnackbar().current?.message).toBe('Text not sent: Bluetooth stack not running'),
      );
      expect(box).toHaveValue('hello');
    });

    it('names the characters the Hub cannot type, and sends nothing', async () => {
      const { sent, user } = setup('keyboard');
      const box = screen.getByRole('textbox', { name: 'Text to type' });

      await user.click(box);
      await user.paste('café (to go)');

      expect(screen.getByText('The Hub cannot type these characters: é ( )')).toBeInTheDocument();
      expect(screen.getByRole('button', { name: 'Send' })).toBeDisabled();
      await user.type(box, '{Enter}');
      expect(sent()).toEqual([]);
    });

    it('keeps the text while the host is not connected: the Hub would drop it', async () => {
      const { sent, user } = setup('keyboard', undefined, memoryStore(), hostStatus(false));
      const box = screen.getByRole('textbox', { name: 'Text to type' });

      await user.type(box, 'hello{Enter}');

      expect(sent()).toEqual([]);
      expect(box).toHaveValue('hello');
      expect(
        screen.getByText('Not sent: Streaming Box is not connected. The text stays here.'),
      ).toBeInTheDocument();
    });

    it('refuses a text longer than the Hub takes, counted in bytes', async () => {
      const { sent, user } = setup('keyboard');
      const box = screen.getByRole('textbox', { name: 'Text to type' });

      // 121 two-byte letters: 242 bytes.
      await user.click(box);
      await user.paste('é'.repeat(121));

      expect(screen.getByText('At most 240 bytes; shorten the text.')).toBeInTheDocument();
      expect(screen.getByRole('button', { name: 'Send' })).toBeDisabled();
      await user.type(box, '{Enter}');
      expect(sent()).toEqual([]);
    });
  });
});

describe('Touchpad', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  afterEach(() => {
    appSnackbar().clear();
  });

  const surface = () => screen.getByRole('application', { name: 'Touchpad' });

  /** Places the surface at 0,0, 300 px wide and 260 px high. */
  function place(element: HTMLElement): void {
    element.getBoundingClientRect = () =>
      ({ left: 0, top: 0, right: 300, bottom: 260, width: 300, height: 260 }) as DOMRect;
  }

  it('moves by the drag times the speed, and shows the move', async () => {
    const { sent } = setup('touchpad');
    place(surface());

    await fireEvent.pointerDown(surface(), { pointerId: 1, clientX: 100, clientY: 100 });
    await fireEvent.pointerMove(surface(), { pointerId: 1, clientX: 110, clientY: 94 });
    await fireEvent.pointerUp(surface(), { pointerId: 1, clientX: 110, clientY: 94 });

    // A move of more than 10 px is no tap: no click after it.
    await vi.waitFor(() =>
      expect(sent()).toEqual([
        { action: 'bt_mouse', dx: 60, dy: -36, buttons: 0, wheel: 0, target: host },
      ]),
    );
    expect(screen.getByText('Moved dx 60, dy -36')).toBeInTheDocument();
  });

  it('clicks on a tap', async () => {
    const { sent } = setup('touchpad');
    place(surface());

    await fireEvent.pointerDown(surface(), { pointerId: 1, clientX: 100, clientY: 100 });
    await fireEvent.pointerUp(surface(), { pointerId: 1, clientX: 100, clientY: 100 });

    await vi.waitFor(() =>
      expect(sent()).toEqual([
        { action: 'bt_mouse', mouseAction: 'click', button: 'left', target: host },
      ]),
    );
    expect(screen.getByText('Tap: left click')).toBeInTheDocument();
  });

  it('scrolls in the right-hand strip, with the wheel and with the wheel buttons', async () => {
    const { sent, user } = setup('touchpad');
    place(surface());

    await fireEvent.pointerDown(surface(), { pointerId: 1, clientX: 290, clientY: 100 });
    await fireEvent.pointerMove(surface(), { pointerId: 1, clientX: 290, clientY: 130 });
    await fireEvent.pointerUp(surface(), { pointerId: 1, clientX: 290, clientY: 130 });
    await fireEvent.wheel(surface(), { deltaY: -100 });
    await user.click(screen.getByRole('button', { name: 'Scroll down' }));

    await vi.waitFor(() => expect(sent().map(({ wheel }) => wheel)).toEqual([-2, 1, -1]));
  });

  it('sends one wheel step per notch, however small the wheel events', async () => {
    const { sent } = setup('touchpad');

    // A trackpad: ten events of 2 px are a fifth of a notch, then the rest of it.
    for (let index = 0; index < 10; index++) await fireEvent.wheel(surface(), { deltaY: 2 });
    expect(sent()).toEqual([]);
    await fireEvent.wheel(surface(), { deltaY: 80 });

    await vi.waitFor(() => expect(sent().map(({ wheel }) => wheel)).toEqual([-1]));
  });

  it('says when the host takes no mouse input', () => {
    setup('touchpad', undefined, memoryStore(), hostStatus(true, ['keyboard', 'media']));
    expect(
      screen.getByText('The host of Streaming Box has no mouse page: it ignores the touchpad.'),
    ).toBeInTheDocument();
  });

  it('scrolls with two fingers, and a tap of one of them clicks nothing', async () => {
    const { sent } = setup('touchpad');
    place(surface());

    await fireEvent.pointerDown(surface(), { pointerId: 1, clientX: 50, clientY: 100 });
    await fireEvent.pointerDown(surface(), { pointerId: 2, clientX: 90, clientY: 100 });
    await fireEvent.pointerMove(surface(), { pointerId: 2, clientX: 90, clientY: 50 });
    await fireEvent.pointerMove(surface(), { pointerId: 1, clientX: 50, clientY: 70 });
    await fireEvent.pointerUp(surface(), { pointerId: 2 });
    // The finger left moves nothing: it would jump from where the other one was.
    await fireEvent.pointerMove(surface(), { pointerId: 1, clientX: 80, clientY: 90 });
    await fireEvent.pointerUp(surface(), { pointerId: 1 });

    await vi.waitFor(() =>
      expect(sent()).toEqual([
        { action: 'bt_mouse', dx: 0, dy: 0, buttons: 0, wheel: 2, target: host },
      ]),
    );
  });

  it('clicks each button', async () => {
    const { sent, user } = setup('touchpad');

    for (const name of ['Left click', 'Middle click', 'Right click']) {
      await user.click(screen.getByRole('button', { name }));
    }

    await vi.waitFor(() =>
      expect(sent().map(({ button }) => button)).toEqual(['left', 'middle', 'right']),
    );
  });

  it('keeps the speed for the next time', async () => {
    const storage = memoryStore();
    const first = setup('touchpad', undefined, storage);
    await first.user.selectOptions(screen.getByRole('combobox', { name: 'Pointer speed' }), '12×');
    first.view.unmount();

    const { sent } = setup('touchpad', undefined, storage);
    expect(screen.getByRole('combobox', { name: 'Pointer speed' })).toHaveValue('12');
    place(surface());
    await fireEvent.pointerDown(surface(), { pointerId: 1, clientX: 100, clientY: 100 });
    await fireEvent.pointerMove(surface(), { pointerId: 1, clientX: 101, clientY: 100 });

    await vi.waitFor(() => expect(sent()[0]).toMatchObject({ dx: 12, dy: 0 }));
  });

  it('says once that the mouse is not getting through', async () => {
    const show = vi.spyOn(appSnackbar(), 'show');
    const { user } = setup('touchpad', async (action) => btRefusedFixture(action));

    await user.click(screen.getByRole('button', { name: 'Left click' }));
    await vi.waitFor(() => expect(show).toHaveBeenCalledTimes(1));
    await user.click(screen.getByRole('button', { name: 'Right click' }));
    await new Promise((resolve) => setTimeout(resolve, 0));

    expect(show).toHaveBeenCalledTimes(1);
    expect(show).toHaveBeenCalledWith('Mouse not sent: Bluetooth stack not running');
    show.mockRestore();
  });

  it('sends the quick shortcuts as keys', async () => {
    const { sent, user } = setup('touchpad');

    for (const name of ['Back', 'Home', 'Play/pause', 'Volume down', 'Volume up']) {
      await user.click(screen.getByRole('button', { name }));
    }

    expect(sent()).toEqual(
      ['back', 'home', 'play_pause', 'vol_down', 'vol_up'].map((key) => ({
        action: 'bt_key',
        key,
        keyAction: 'tap',
        target: host,
      })),
    );
  });
});
