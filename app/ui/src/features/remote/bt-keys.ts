import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { deviceTransports } from '../../lib/services/devices';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { hasAddress } from '../settings/bluetooth/bt-model';
import { commandNamed, type RemoteKey } from './keys';

/**
 * The keys of the Bluetooth keyboard (docs/UI_DESIGN.md 7.3, UI_INVENTORY 3.17, 9.02 to 9.04).
 * `code` is the name `hub_btstack` gives the key (payload/source/hub_btstack/bt_hid.c,
 * `send_host_named_key`); the legacy remote's `caps_lock`, `bracket_left`, `quote`, `dot`,
 * `prev_track` and `next_track` are not among them, so those keys typed nothing there.
 */
export interface BtKey {
  readonly code: string;
  /** The caption: a translated name, or the character the key types. */
  readonly label: MessageKey | { readonly text: string };
  /** A held key goes down and stays down, the host repeating it, until it is let go. */
  readonly repeats: boolean;
  /**
   * `hub_btstack` sends it as a consumer (media) key, which carries no modifier
   * (`send_host_consumer_report`): Ctrl then Mute would be a plain Mute.
   */
  readonly consumer?: true;
}

/** A modifier is a toggle: it applies to the next key, then lets go (as the legacy page). */
export type BtModifier = 'ctrl' | 'shift' | 'alt' | 'win';

export const BT_MODIFIERS: readonly BtModifier[] = ['ctrl', 'shift', 'alt', 'win'];

const char = (code: string, text = code.toUpperCase()): BtKey => ({
  code,
  label: { text },
  repeats: true,
});
const named = (code: string, label: MessageKey, repeats = false): BtKey => ({
  code,
  label,
  repeats,
});
const consumer = (code: string, label: MessageKey, repeats = false): BtKey => ({
  ...named(code, label, repeats),
  consumer: true,
});
const letters = (row: string) => [...row].map((letter) => char(letter));

/** One row of the keyboard: its keys, and its modifiers before and after them. */
export interface BtKeyRow {
  readonly before?: readonly BtModifier[];
  readonly keys: readonly BtKey[];
  readonly after?: readonly BtModifier[];
}

/** A US layout, as the host reads the key codes; arrows are in the navigation block. */
export const KEYBOARD_ROWS: readonly BtKeyRow[] = [
  {
    keys: [
      named('escape', 'bt_input.key_escape'),
      ...Array.from({ length: 12 }, (_, index) => char(`f${index + 1}`, `F${index + 1}`)),
      named('insert', 'bt_input.key_insert'),
      named('delete', 'bt_input.key_delete', true),
    ],
  },
  {
    keys: [
      char('grave', '`'),
      ...letters('1234567890'),
      char('minus', '-'),
      char('equal', '='),
      named('backspace', 'bt_input.key_backspace', true),
    ],
  },
  {
    keys: [
      named('tab', 'bt_input.key_tab'),
      ...letters('qwertyuiop'),
      char('leftbracket', '['),
      char('rightbracket', ']'),
      char('backslash', '\\'),
    ],
  },
  {
    keys: [
      named('capslock', 'bt_input.key_caps_lock'),
      ...letters('asdfghjkl'),
      char('semicolon', ';'),
      char('apostrophe', "'"),
      named('enter', 'bt_input.key_enter'),
    ],
  },
  {
    before: ['shift'],
    keys: [...letters('zxcvbnm'), char('comma', ','), char('period', '.'), char('slash', '/')],
  },
  {
    before: ['ctrl', 'win', 'alt'],
    keys: [
      named('space', 'bt_input.key_space', true),
      // No Home: `hub_btstack`'s `home` is Android's Home, in the navigation block; it has no
      // name for the keyboard's Home (usage 0x4A) yet.
      named('end', 'bt_input.key_end'),
      named('pageup', 'bt_input.key_page_up', true),
      named('pagedown', 'bt_input.key_page_down', true),
    ],
  },
];

/** The D-pad and the keys around it (9.03): Back is Android's, Home and Menu too. */
export const NAV_KEYS = {
  up: named('up', 'remote.key_up', true),
  down: named('down', 'remote.key_down', true),
  left: named('left', 'remote.key_left', true),
  right: named('right', 'remote.key_right', true),
  select: named('select', 'remote.key_select'),
  back: consumer('back', 'remote.key_back'),
  home: consumer('home', 'remote.key_home'),
  menu: consumer('menu', 'remote.key_menu'),
} as const satisfies Record<string, BtKey>;

const PLAY_PAUSE = consumer('play_pause', 'bt_input.key_play_pause');
const VOLUME_DOWN = consumer('vol_down', 'remote.key_volume_down', true);
const VOLUME_UP = consumer('vol_up', 'remote.key_volume_up', true);

/** Media keys and the quick shortcuts, previous and next track (9.04, 3.17). */
export const MEDIA_KEYS: readonly BtKey[] = [
  consumer('prev', 'bt_input.key_previous_track'),
  consumer('rewind', 'remote.key_rewind', true),
  PLAY_PAUSE,
  consumer('fastforward', 'remote.key_fast_forward', true),
  consumer('next', 'bt_input.key_next_track'),
  VOLUME_DOWN,
  consumer('mute', 'remote.key_mute'),
  VOLUME_UP,
];

/** The shortcuts beside the touchpad, as the legacy Mouse view had them. */
export const TOUCHPAD_SHORTCUTS: readonly BtKey[] = [
  NAV_KEYS.back,
  NAV_KEYS.home,
  PLAY_PAUSE,
  VOLUME_DOWN,
  VOLUME_UP,
];

/**
 * The saved commands a key falls back to when the Hub cannot send it over Bluetooth (UI_INVENTORY
 * 3.19), first found wins, as the legacy remote's `data-fallback`. A combined device can then
 * still send it, by infrared for one.
 */
const FALLBACKS: Readonly<Record<string, readonly string[]>> = {
  up: ['DirectionUp', 'Up'],
  down: ['DirectionDown', 'Down'],
  left: ['DirectionLeft', 'Left'],
  right: ['DirectionRight', 'Right'],
  select: ['Select', 'OK', 'Enter'],
  enter: ['Select', 'OK', 'Enter'],
  back: ['Back', 'Return', 'Exit'],
  escape: ['Back', 'Return', 'Exit'],
  backspace: ['Back', 'Return', 'Clear'],
  home: ['Home'],
  menu: ['Menu'],
  play_pause: ['PlayPause', 'Play', 'Pause'],
  mute: ['Mute'],
  vol_up: ['VolumeUp'],
  vol_down: ['VolumeDown'],
  prev: ['PreviousTrack', 'PrevTrack', 'Previous', 'SkipBack'],
  next: ['NextTrack', 'Next', 'SkipForward'],
  rewind: ['Rewind'],
  fastforward: ['FastForward'],
  space: ['Space'],
};

/** The device's saved command a key falls back to; a key with modifiers has none. */
export function fallbackCommand(device: Device, code: string): DeviceCommand | undefined {
  const names = Object.hasOwn(FALLBACKS, code) ? FALLBACKS[code] : [];
  return names.map((name) => commandNamed(device, name)).find((found) => found !== undefined);
}

export function keyLabel({ label }: BtKey): string {
  return typeof label === 'string' ? t(label) : label.text;
}

export const MODIFIER_LABELS: Readonly<Record<BtModifier, MessageKey>> = {
  ctrl: 'bt_input.key_ctrl',
  shift: 'bt_input.key_shift',
  alt: 'bt_input.key_alt',
  win: 'bt_input.key_win',
};

/** The name the Hub reads: the modifiers held, then the key (`ctrl+shift+t`). */
export function withModifiers(code: string, modifiers: ReadonlySet<BtModifier>): string {
  return [...BT_MODIFIERS.filter((modifier) => modifiers.has(modifier)), code].join('+');
}

/**
 * The key as the remote's keys take one: it "sends" the key name to the device, which
 * {@link BtSender} turns into a Bluetooth key for the device's host.
 */
export function btRemoteKey(
  key: BtKey,
  device: Device,
  modifiers: ReadonlySet<BtModifier> = new Set(),
): RemoteKey {
  const label = keyLabel(key);
  const prefix = BT_MODIFIERS.filter((modifier) => modifiers.has(modifier))
    .map((modifier) => `${t(MODIFIER_LABELS[modifier])}+`)
    .join('');
  return {
    label: `${prefix}${label}`,
    binding: { device, command: { name: withModifiers(key.code, modifiers) } },
    repeats: key.repeats,
  };
}

/** The activity's device the keyboard and the touchpad go to: its first Bluetooth one. */
export function bluetoothDevice(devices: readonly Device[]): Device | undefined {
  return devices.find((device) => deviceTransports(device).includes('bluetooth'));
}

/** The host a device's keys go to (`bdaddr`, `btHost` in older files); none: the default host. */
export function deviceHost(device: Device): string | undefined {
  const addr = device.bdaddr ?? device.btHost;
  return hasAddress(addr) ? addr : undefined;
}
