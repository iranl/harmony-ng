import { t } from '../../lib/i18n/index.svelte';
import {
  BT_MODIFIERS,
  KEYBOARD_ROWS,
  keyLabel,
  MODIFIER_LABELS,
  NAV_KEYS,
  withModifiers,
  type BtKey,
  type BtModifier,
} from '../remote/bt-keys';

/**
 * Ctrl, Shift, Alt and Win on a saved Bluetooth command (docs/BLUETOOTH_HID_CODES.md, Built-in Key
 * Names): the Hub reads them in front of a keyboard key name, `ctrl+shift+t`, and sends them with
 * the key (payload/source/hub_btstack/bt_hid.c, `send_host_named_key`). A `HID:07:<usage>` code
 * (or Logitech's `G:HID 16 Bit:()(07000017)():1`) goes out without modifiers, so a chord turns it
 * into the key's name; a consumer (media) key, a PS3 key or a script takes none. A single capital
 * letter goes out with Shift.
 */

/** The keyboard usages (page 07) the Hub has a name for, with that name (exported for the tests). */
export const USAGE_NAMES: ReadonlyMap<number, string> = new Map<number, string>([
  ...Array.from({ length: 26 }, (_, i) => [0x04 + i, String.fromCharCode(0x61 + i)] as const),
  ...Array.from({ length: 9 }, (_, i) => [0x1e + i, String(i + 1)] as const),
  [0x27, '0'],
  [0x28, 'enter'],
  [0x29, 'escape'],
  [0x2a, 'backspace'],
  [0x2b, 'tab'],
  [0x2c, 'space'],
  [0x2d, 'minus'],
  [0x2e, 'equal'],
  [0x2f, 'leftbracket'],
  [0x30, 'rightbracket'],
  [0x31, 'backslash'],
  [0x33, 'semicolon'],
  [0x34, 'apostrophe'],
  [0x35, 'grave'],
  [0x36, 'comma'],
  [0x37, 'period'],
  [0x38, 'slash'],
  [0x39, 'capslock'],
  ...Array.from({ length: 12 }, (_, i) => [0x3a + i, `f${i + 1}`] as const),
  [0x49, 'insert'],
  [0x4a, 'keyboardhome'],
  [0x4b, 'pageup'],
  [0x4c, 'delete'],
  [0x4d, 'end'],
  [0x4e, 'pagedown'],
  [0x4f, 'right'],
  [0x50, 'left'],
  [0x51, 'down'],
  [0x52, 'up'],
]);

/**
 * Names of keyboard keys the Hub sends with modifiers, besides those of {@link USAGE_NAMES}
 * (exported for the tests).
 */
export const OTHER_NAMES = [
  'esc',
  'select',
  'ok',
  'directionup',
  'directiondown',
  'directionleft',
  'directionright',
  'arrowup',
  'arrowdown',
  'arrowleft',
  'arrowright',
  ...Array.from({ length: 10 }, (_, d) => `number${d}`),
];
const KEY_NAMES: ReadonlySet<string> = new Set([...USAGE_NAMES.values(), ...OTHER_NAMES]);

/** Each modifier the Hub reads, with the ways it may be written. */
const PREFIXES: readonly (readonly [BtModifier, readonly string[]])[] = [
  ['ctrl', ['ctrl']],
  ['shift', ['shift']],
  ['alt', ['alt']],
  ['win', ['win', 'gui', 'cmd']],
];

export interface BtChord {
  readonly modifiers: ReadonlySet<BtModifier>;
  /** The key: a name the Hub sends with modifiers, or null when the code takes none. */
  readonly key: string | null;
}

/** The usage page and usage of Logitech's `G:HID` form: its first bracket of six or more hex digits. */
function logitechUsage(code: string): [number, number] | null {
  if (!/^G:HID/i.test(code)) return null;
  for (const [, inner] of code.matchAll(/\(([^()]*)\)/g)) {
    if (/^[0-9a-f]{6,}$/i.test(inner!)) {
      const value = parseInt(inner!, 16);
      const high = Math.floor(value / 0x1000000) & 0xff;
      return [high || Math.floor(value / 0x10000) & 0xff, value & 0xffff];
    }
  }
  return null;
}

/** The key name of a keyboard HID code (page 07) the Hub has a name for, else null. */
function usageName(code: string): string | null {
  const match = /^HID:0?7:([0-9a-f]{1,4})$/i.exec(code);
  if (match) return USAGE_NAMES.get(parseInt(match[1]!, 16)) ?? null;
  const logitech = logitechUsage(code);
  return logitech && logitech[0] === 0x07 ? (USAGE_NAMES.get(logitech[1]) ?? null) : null;
}

/** Whether `name` is a keyboard key the Hub sends with modifiers (a letter in either case). */
const isKeyName = (name: string): boolean =>
  /^[a-z]$/i.test(name) || KEY_NAMES.has(name.toLowerCase());

/** The modifiers of a code and its key; a code that takes none has no key and no modifiers. */
export function parseChord(code: string): BtChord {
  const trimmed = code.trim();
  const fromUsage = usageName(trimmed);
  if (fromUsage) return { modifiers: new Set(), key: fromUsage };
  const modifiers = new Set<BtModifier>();
  let rest = trimmed;
  for (;;) {
    const found = PREFIXES.find(([, names]) =>
      names.some((name) => rest.toLowerCase().startsWith(`${name}+`)),
    );
    if (!found) break;
    const written = found[1].find((name) => rest.toLowerCase().startsWith(`${name}+`))!;
    modifiers.add(found[0]);
    rest = rest.slice(written.length + 1);
  }
  if (!isKeyName(rest)) return { modifiers: new Set(), key: null };
  // The Hub sends a single capital letter with Shift: the chord says so, and Shift off gives `t`.
  if (/^[A-Z]$/.test(rest)) {
    modifiers.add('shift');
    return { modifiers, key: rest.toLowerCase() };
  }
  return { modifiers, key: rest };
}

/**
 * The code with these modifiers: the key's name with them in front, in the Hub's order
 * (`ctrl+shift+alt+win+`); without modifiers, the plain key. Unchanged for a code that takes none.
 */
export function withChord(code: string, modifiers: ReadonlySet<BtModifier>): string {
  const { key } = parseChord(code);
  if (key === null) return code;
  if (modifiers.size === 0 && usageName(code.trim())) return code.trim();
  return withModifiers(key, modifiers);
}

/** The keyboard's keys by the name the Hub gives them, for their captions. */
const CAPTIONS: ReadonlyMap<string, BtKey> = new Map(
  [...KEYBOARD_ROWS.flatMap((row) => row.keys), ...Object.values(NAV_KEYS)]
    .filter((key) => !key.consumer)
    .map((key) => [key.code, key]),
);

/** The other names of a key, by the name its caption is under. */
const SAME_KEY: Readonly<Record<string, string>> = {
  esc: 'escape',
  ok: 'select',
  directionup: 'up',
  directiondown: 'down',
  directionleft: 'left',
  directionright: 'right',
  arrowup: 'up',
  arrowdown: 'down',
  arrowleft: 'left',
  arrowright: 'right',
  ...Object.fromEntries(Array.from({ length: 10 }, (_, d) => [`number${d}`, String(d)])),
};

/** A key as the keyboard captions it ("Page down", "[", "F4", "T"); else as it is written. */
function keyCaption(key: string): string {
  const name = key.toLowerCase();
  const caption = CAPTIONS.get(Object.hasOwn(SAME_KEY, name) ? SAME_KEY[name]! : name);
  return caption ? keyLabel(caption) : key;
}

/** How a chord reads, "Ctrl+Shift+T"; empty for a code without modifiers. */
export function chordLabel(code: string): string {
  const { modifiers, key } = parseChord(code);
  if (key === null || modifiers.size === 0) return '';
  const keyText = keyCaption(key);
  return [
    ...BT_MODIFIERS.filter((modifier) => modifiers.has(modifier)).map((modifier) =>
      t(MODIFIER_LABELS[modifier]),
    ),
    keyText,
  ].join('+');
}
