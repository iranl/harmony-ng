import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { RfSlot } from '../../../lib/services/types';
import {
  COMPANION,
  GESTURE_PAD,
  type Glyph,
  KEYBOARD,
  keyName,
  NUMBER_PAD,
  remoteModel,
  SMART_CONTROL,
  SMART_KEYBOARD,
  TOUCH_REMOTE,
  type KeyShape,
  type RemoteDrawing,
} from './remote-drawings';

// Shows which message a text comes from, for the test that every key has one.
const messages = vi.hoisted(() => ({ shown: false }));
vi.mock('../../../lib/i18n/index.svelte', async (original) => {
  const i18n = await original<typeof import('../../../lib/i18n/index.svelte')>();
  const t: typeof i18n.t = (key, params) => (messages.shown ? `<${key}>` : i18n.t(key, params));
  return { ...i18n, t };
});

const slot = (fields: Partial<RfSlot>): RfSlot => ({ slot: 1, active: true, ...fields });
const ids = (keys: readonly { id: string }[]) => keys.map((key) => key.id);
const series = (prefix: string, names: readonly (string | number)[]) =>
  names.map((name) => `${prefix}${name}`);

/**
 * The key names hub_rf gives a Smart Keyboard's keys (payload/source/rf_keymap.c): those
 * map_smart_keyboard_code() names itself, then map_button_code()'s, which it falls back on.
 */
const SMART_KEYBOARD_NAMES = [
  ...['Media', 'Home', 'Search', 'SkipForward', 'SkipBackward', 'PlayPause'],
  ...['Dvr', 'Guide', 'Info', 'Menu', 'Exit', 'Escape', 'Back', 'Tab', 'Space', 'CapsLock'],
  ...['Minus', 'Equal', 'BracketLeft', 'BracketRight', 'Backslash', 'Semicolon', 'Apostrophe'],
  ...['Grave', 'Comma', 'Period', 'Slash', 'Insert', 'Delete', 'End'],
  ...series('Key', [...'ABCDEFGHIJKLMNOPQRSTUVWXYZ']),
  ...series('F', [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12]),
];
const BUTTON_CODE_NAMES = [
  ...['PowerOffActivity', 'WatchTVActivity', 'MusicActivity', 'MovieActivity'],
  ...['UpArrow', 'DownArrow', 'Select', 'NumberEnter', 'NumberPlus', 'Live'],
  ...series('Direction', ['Up', 'Down', 'Left', 'Right']),
  ...['VolumeUp', 'VolumeDown', 'VolumeMute', 'ChannelUp', 'ChannelDown'],
  ...['Play', 'Pause', 'Record', 'FastForward', 'Rewind', 'Stop', 'Red', 'Green', 'Yellow', 'Blue'],
  ...series('Number', [0, 1, 2, 3, 4, 5, 6, 7, 8, 9]),
  ...['Ha1', 'Ha2', 'Ha3', 'Ha4', 'RockerUp', 'RockerDown', 'Tap'],
  ...series('Swipe', ['Up', 'Down', 'Left', 'Right']),
];

describe('remote-drawings', () => {
  beforeEach(async () => {
    messages.shown = false;
    await setLocale('fr');
  });

  it('names every key of every picture in the user language', () => {
    messages.shown = true;
    const drawings = [
      ...[TOUCH_REMOTE, COMPANION, SMART_CONTROL, SMART_KEYBOARD],
      ...[NUMBER_PAD, GESTURE_PAD, KEYBOARD],
    ];
    for (const id of new Set(drawings.flatMap((drawing) => ids(drawing.keys)))) {
      expect(keyName(id), id).toMatch(/^<remote_keys\.\w+>$/);
    }
    messages.shown = false;
    expect(keyName('Number7')).toBe('Chiffre 7');
    expect(keyName('VolumeUp')).toBe('Volume +');
    expect(keyName('KeyQ')).toBe('Lettre Q');
    expect(keyName('F11')).toBe('Touche de fonction 11');
    // A key this app does not know keeps the Hub's name.
    expect(keyName('Live')).toBe('Live');
  });

  it('draws each key once, the Companion with home keys and the Smart Control with playback', () => {
    for (const drawing of [TOUCH_REMOTE, COMPANION, SMART_CONTROL]) {
      expect(new Set(ids(drawing.keys)).size).toBe(drawing.keys.length);
    }
    expect(ids(COMPANION.keys)).toEqual(expect.arrayContaining(['Ha1', 'RockerUp', 'Number0']));
    expect(ids(SMART_CONTROL.keys)).not.toContain('Ha1');
    expect(ids(SMART_CONTROL.keys)).toEqual(expect.arrayContaining(['Play', 'Number0']));
  });

  it('draws and names the home keys as each remote sends them', () => {
    // The Companion sends Light 2 as Ha2 (0x0FF3) and Plug 1 as Ha3 (0x0FF4) (#825, #900). An Elite
    // sends them the other way round: its Plug 1 is KEY_PROG2 (Ha2), its Light 2 KEY_PROG3 (Ha3).
    const top = (key: KeyShape) => key.rect?.[1] ?? 0;
    const column = (drawing: RemoteDrawing, glyph: Glyph) =>
      ids(drawing.keys.filter((key) => key.glyph === glyph).sort((a, b) => top(a) - top(b)));
    messages.shown = true;
    for (const [drawing, model, lights, plugs] of [
      [COMPANION, 'companion', ['Ha1', 'Ha2'], ['Ha3', 'Ha4']],
      [TOUCH_REMOTE, 'touch', ['Ha1', 'Ha3'], ['Ha2', 'Ha4']],
    ] as const) {
      expect(column(drawing, 'bulb'), model).toEqual(lights);
      expect(column(drawing, 'plug'), model).toEqual(plugs);
      expect(
        [...lights, ...plugs].map((id) => keyName(id, model)),
        model,
      ).toEqual([
        '<remote_keys.light_1>',
        '<remote_keys.light_2>',
        '<remote_keys.plug_1>',
        '<remote_keys.plug_2>',
      ]);
    }
  });

  it("draws the Smart Keyboard's keys once each, under names hub_rf gives them", () => {
    const drawn = ids([...SMART_KEYBOARD.keys, ...KEYBOARD.keys]);
    expect(new Set(drawn).size).toBe(drawn.length);
    const named = new Set([...SMART_KEYBOARD_NAMES, ...BUTTON_CODE_NAMES]);
    expect(drawn.filter((id) => !named.has(id))).toEqual([]);
    expect(drawn).toEqual(expect.arrayContaining(['Escape', 'UpArrow', 'DownArrow', 'Space']));
    // Every key map_smart_keyboard_code() names itself is on one of the two pictures.
    expect(SMART_KEYBOARD_NAMES.filter((id) => !drawn.includes(id))).toEqual([]);
  });

  it('picks the picture from the slot the RF status reports', () => {
    expect(remoteModel(slot({ model: 'elite', has_screen: true }))).toBe('touch');
    expect(remoteModel(slot({ model: 'smart_control', has_screen: false }))).toBe('smart_control');
    expect(remoteModel(slot({ model: 'companion' }))).toBe('companion');
    expect(remoteModel(slot({ model: 'smart_keyboard', has_screen: false }))).toBe(
      'smart_keyboard',
    );
    expect(remoteModel(slot({ model: 'unknown', has_screen: false }))).toBe('companion');
    expect(remoteModel(undefined)).toBe('touch');
  });
});
