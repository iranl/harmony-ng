import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import { chordLabel, OTHER_NAMES, parseChord, USAGE_NAMES, withChord } from './bt-chord';

/**
 * The keyboard keys `send_host_named_key` sends by name (payload/source/hub_btstack/bt_hid.c), with
 * the usage it sends each with; letters and F-keys are parsed there, not listed.
 */
function hubKeyboardNames(): Map<string, number> {
  const source = readFileSync(
    resolve(process.cwd(), '../../payload/source/hub_btstack/bt_hid.c'),
    'utf8',
  );
  const body = source.slice(
    source.indexOf('bool send_host_named_key(const char *name)'),
    source.indexOf('bool send_host_named_key_ex('),
  );
  const names = new Map<string, number>();
  for (const line of body.split('\n')) {
    const usage = /send_host_keyboard_report\(mod, 0x([0-9a-f]+)\)/i.exec(line);
    if (!usage) continue;
    for (const match of line.matchAll(/str(?:case)?cmp\(name, "([^"]+)"\)/g)) {
      names.set(match[1]!.toLowerCase(), parseInt(usage[1]!, 16));
    }
  }
  return names;
}

beforeEach(() => setLocale('en'));

describe('bt-chord', () => {
  it('reads the modifiers in front of a keyboard key name, written any way the Hub takes', () => {
    expect(parseChord('ctrl+shift+t')).toEqual({ modifiers: new Set(['ctrl', 'shift']), key: 't' });
    expect(parseChord('GUI+Alt+F4')).toEqual({ modifiers: new Set(['win', 'alt']), key: 'F4' });
    expect(parseChord('cmd+tab').modifiers).toEqual(new Set(['win']));
    expect(parseChord('pagedown')).toEqual({ modifiers: new Set(), key: 'pagedown' });
  });

  it('names each usage as the Hub does, and knows every keyboard name the Hub sends', () => {
    const hub = hubKeyboardNames();
    expect(hub.size).toBeGreaterThan(50);
    for (const [usage, name] of USAGE_NAMES) {
      if (/^[a-z]$/.test(name)) expect(usage).toBe(0x04 + name.charCodeAt(0) - 0x61);
      else if (/^f\d+$/.test(name)) expect(usage).toBe(0x3a + Number(name.slice(1)) - 1);
      else expect([name, hub.get(name)]).toEqual([name, usage]);
    }
    const known = new Set([...USAGE_NAMES.values(), ...OTHER_NAMES]);
    for (const name of hub.keys()) expect([name, known.has(name)]).toEqual([name, true]);
    for (const name of OTHER_NAMES) expect([name, hub.has(name)]).toEqual([name, true]);
    // every usage the Hub sends by a name has that name here, letters and F1 to F12 too
    const usages = new Set(USAGE_NAMES.keys());
    for (const usage of [...hub.values(), ...Array.from({ length: 26 }, (_, i) => 0x04 + i)]) {
      expect([usage, usages.has(usage)]).toEqual([usage, true]);
    }
    for (let f = 0; f < 12; f++) expect(USAGE_NAMES.get(0x3a + f)).toBe(`f${f + 1}`);
  });

  it('reads a single capital letter as Shift and the small letter, as the Hub sends it', () => {
    expect(parseChord('ctrl+T')).toEqual({ modifiers: new Set(['ctrl', 'shift']), key: 't' });
    expect(chordLabel('ctrl+T')).toBe('Ctrl+Shift+T');
    expect(withChord('T', new Set(['ctrl', 'shift']))).toBe('ctrl+shift+t');
    expect(chordLabel(withChord('T', new Set(['ctrl', 'shift'])))).toBe('Ctrl+Shift+T');
    expect(withChord('shift+T', new Set())).toBe('t');
    expect(parseChord('T')).toEqual({ modifiers: new Set(['shift']), key: 't' });
  });

  it('takes a keyboard HID code the Hub has a name for as that key', () => {
    expect(parseChord('HID:07:0017')).toEqual({ modifiers: new Set(), key: 't' });
    expect(parseChord('G:HID 16 Bit:()(07000017)():1')).toEqual({ modifiers: new Set(), key: 't' });
    expect(withChord('G:HID 16 Bit:()(07000017)():1', new Set(['ctrl']))).toBe('ctrl+t');
    expect(withChord(' G:HID 16 Bit:()(07000017)():1', new Set())).toBe(
      'G:HID 16 Bit:()(07000017)():1',
    );
    expect(parseChord('G:HID 16 Bit:()(0C0000E9)():1').key).toBeNull();
    // usage 0x30 is a key on the keyboard page (07), Power on the consumer page (0C)
    expect(parseChord('G:HID 16 Bit:()(0C000030)():1').key).toBeNull();
    expect(parseChord('HID:0C:0030').key).toBeNull();
    expect(parseChord('HID:07:0052').key).toBe('up');
    expect(parseChord('HID:07:003D').key).toBe('f4');
  });

  it('gives no key to a code that takes no modifiers', () => {
    for (const code of [
      'HID:0C:00E9',
      'HID:0C:0030',
      'HID:07:0065',
      'PS3:43',
      'BT:SCRIPT:KEY a',
      'ctrl+mute',
      'Mute',
      '',
    ]) {
      expect(parseChord(code)).toEqual({ modifiers: new Set(), key: null });
    }
  });

  it('writes the modifiers in the Hub order, and keeps a HID code without them', () => {
    expect(withChord('HID:07:0017', new Set(['shift', 'ctrl']))).toBe('ctrl+shift+t');
    expect(withChord('ctrl+shift+t', new Set(['shift']))).toBe('shift+t');
    expect(withChord('ctrl+t', new Set())).toBe('t');
    expect(withChord(' HID:07:0017 ', new Set())).toBe('HID:07:0017');
    expect(withChord('gui+tab', new Set(['win', 'alt']))).toBe('alt+win+tab');
    expect(withChord('HID:0C:00E9', new Set(['ctrl']))).toBe('HID:0C:00E9');
    expect(withChord('HID:0C:0030', new Set(['ctrl']))).toBe('HID:0C:0030');
  });

  it('reads a chord as the keys say it', async () => {
    expect(chordLabel('ctrl+shift+t')).toBe('Ctrl+Shift+T');
    expect(chordLabel('alt+f4')).toBe('Alt+F4');
    expect(chordLabel('win+pagedown')).toBe('Win+Page down');
    expect(chordLabel('ctrl+leftbracket')).toBe('Ctrl+[');
    expect(chordLabel('ctrl+keyboardhome')).toBe('Ctrl+Home');
    expect(chordLabel('alt+arrowup')).toBe('Alt+Up');
    expect(chordLabel('ctrl+number5')).toBe('Ctrl+5');
    await setLocale('de');
    expect(chordLabel('ctrl+pagedown')).toBe('Strg+Bild ab');
    await setLocale('en');
    expect(chordLabel('t')).toBe('');
    expect(chordLabel('HID:0C:00E9')).toBe('');
  });
});
