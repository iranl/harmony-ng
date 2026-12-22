import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { Device } from '../../lib/services/types';
import { receiver, streamer, tv } from '../../test/fixtures/remote';
import {
  bluetoothDevice,
  btRemoteKey,
  deviceHost,
  fallbackCommand,
  KEYBOARD_ROWS,
  MEDIA_KEYS,
  NAV_KEYS,
  TOUCHPAD_SHORTCUTS,
  withModifiers,
} from './bt-keys';

/** The names `send_host_named_key` takes (payload/source/hub_btstack/bt_hid.c). */
function hubKeyNames(): Set<string> {
  const source = readFileSync(
    resolve(process.cwd(), '../../payload/source/hub_btstack/bt_hid.c'),
    'utf8',
  );
  const body = source.slice(
    source.indexOf('bool send_host_named_key(const char *name)'),
    source.indexOf('bool send_host_named_key_ex('),
  );
  const named = [...body.matchAll(/str(?:case)?cmp\(name, "([^"]+)"\)/g)].map((match) =>
    match[1].toLowerCase(),
  );
  // Then F1 to F12 and single letters, parsed rather than listed.
  const parsed = [
    ...Array.from({ length: 12 }, (_, index) => `f${index + 1}`),
    ...'abcdefghijklmnopqrstuvwxyz',
  ];
  return new Set([...named, ...parsed]);
}

/** The names `send_host_named_key` sends with `send_host_consumer_report`. */
function hubConsumerNames(): Set<string> {
  const lines = readFileSync(
    resolve(process.cwd(), '../../payload/source/hub_btstack/bt_hid.c'),
    'utf8',
  ).split('\n');
  return new Set(
    lines
      .filter((line) => line.includes('send_host_consumer_report(0x'))
      .flatMap((line) => [...line.matchAll(/strcasecmp\(name, "([^"]+)"\)/g)])
      .map((match) => match[1].toLowerCase()),
  );
}

const allKeys = [
  ...KEYBOARD_ROWS.flatMap((row) => row.keys),
  ...Object.values(NAV_KEYS),
  ...MEDIA_KEYS,
  ...TOUCHPAD_SHORTCUTS,
];

describe('Bluetooth keys', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('names every key as hub_btstack knows it', () => {
    const known = hubKeyNames();
    expect(allKeys.filter(({ code }) => !known.has(code)).map(({ code }) => code)).toEqual([]);
  });

  it('marks the keys hub_btstack sends as consumer keys, which take no modifier', () => {
    const consumer = hubConsumerNames();
    const wrong = allKeys.filter((key) => consumer.has(key.code) !== (key.consumer ?? false));
    expect(wrong.map(({ code }) => code)).toEqual([]);
  });

  it('has the full keyboard: Esc, F1 to F12, Ins, Del, End, Page up and down', () => {
    const codes = KEYBOARD_ROWS.flatMap((row) => row.keys.map(({ code }) => code));
    for (const code of [
      'escape',
      'f1',
      'f12',
      'insert',
      'delete',
      'keyboardhome',
      'end',
      'pageup',
    ]) {
      expect(codes).toContain(code);
    }
    // hub_btstack's `home` is Android's Home key, not the keyboard's: it is in the D-pad block.
    expect(codes).not.toContain('home');
    expect(codes).toContain('pagedown');
    expect(new Set(codes).size).toBe(codes.length);
    expect(KEYBOARD_ROWS.flatMap((row) => [...(row.before ?? []), ...(row.after ?? [])])).toEqual([
      'shift',
      'ctrl',
      'win',
      'alt',
    ]);
  });

  it('puts the modifiers before the key, in the order the Hub reads them', () => {
    expect(withModifiers('t', new Set())).toBe('t');
    expect(withModifiers('t', new Set(['shift', 'ctrl']))).toBe('ctrl+shift+t');
    expect(withModifiers('delete', new Set(['win', 'alt', 'shift', 'ctrl']))).toBe(
      'ctrl+shift+alt+win+delete',
    );
  });

  it('makes a remote key that sends the key name to the device, named with its modifiers', () => {
    const key = btRemoteKey(NAV_KEYS.up, streamer);
    expect(key).toEqual({
      label: 'Up',
      binding: { device: streamer, command: { name: 'up' } },
      repeats: true,
    });

    const letter = KEYBOARD_ROWS[2].keys.find(({ code }) => code === 'q')!;
    const modified = btRemoteKey(letter, streamer, new Set(['ctrl', 'shift']));
    expect(modified.label).toBe('Ctrl+Shift+Q');
    expect(modified.binding?.command.name).toBe('ctrl+shift+q');
  });

  it('repeats the keys a person holds to repeat, not the toggles', () => {
    const repeats = (code: string) => allKeys.find((key) => key.code === code)!.repeats;
    for (const code of ['a', '1', 'backspace', 'delete', 'space', 'up', 'vol_up', 'pagedown']) {
      expect(repeats(code), code).toBe(true);
    }
    for (const code of ['escape', 'enter', 'capslock', 'play_pause', 'mute', 'home', 'menu']) {
      expect(repeats(code), code).toBe(false);
    }
  });

  describe('fallbackCommand', () => {
    it('finds the first saved command of the function, names folded', () => {
      expect(fallbackCommand(streamer, 'back')?.name).toBe('Back');
      expect(fallbackCommand(streamer, 'escape')?.name).toBe('Back');
      expect(fallbackCommand(streamer, 'select')?.name).toBe('Select');
      expect(fallbackCommand(streamer, 'play_pause')?.name).toBe('PlayPause');
      expect(fallbackCommand(streamer, 'prev')?.name).toBe('SkipBack');
      expect(fallbackCommand(receiver, 'enter')?.name).toBe('Enter');
      expect(fallbackCommand(receiver, 'vol_up')?.name).toBe('VolumeUp');
    });

    it('tries the names in order: Return before Exit for Back', () => {
      const device: Device = {
        ...tv,
        commands: [{ name: 'Exit' }, { name: 'Return' }],
      };
      expect(fallbackCommand(device, 'back')?.name).toBe('Return');
    });

    it('has none for a key with modifiers, a letter, or a device without the command', () => {
      expect(fallbackCommand(streamer, 'ctrl+back')).toBeUndefined();
      expect(fallbackCommand(streamer, 'a')).toBeUndefined();
      expect(fallbackCommand(streamer, 'mute')).toBeUndefined();
      // An inherited property is no fallback list.
      expect(fallbackCommand(streamer, 'constructor')).toBeUndefined();
    });
  });

  it('takes the first Bluetooth device of the activity', () => {
    expect(bluetoothDevice([receiver, tv])).toBeUndefined();
    expect(bluetoothDevice([receiver, streamer, tv])).toBe(streamer);
    const combined: Device = { ...tv, id: '9', type: 'Combined', transports: ['ir', 'bt'] };
    expect(bluetoothDevice([receiver, combined, streamer])).toBe(combined);
  });

  it('sends to the linked host, the default one when there is none', () => {
    expect(deviceHost(streamer)).toBe('AA:BB:CC:DD:EE:01');
    expect(deviceHost({ ...streamer, bdaddr: undefined, btHost: 'AA:BB:CC:DD:EE:02' })).toBe(
      'AA:BB:CC:DD:EE:02',
    );
    expect(deviceHost({ ...streamer, bdaddr: '00:00:00:00:00:00' })).toBeUndefined();
    expect(deviceHost({ ...streamer, bdaddr: '' })).toBeUndefined();
    expect(deviceHost(receiver)).toBeUndefined();
  });
});
