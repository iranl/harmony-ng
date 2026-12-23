import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import { chordLabel, parseChord, withChord } from './bt-chord';

beforeEach(() => setLocale('en'));

describe('bt-chord', () => {
  it('reads the modifiers in front of a keyboard key name, written any way the Hub takes', () => {
    expect(parseChord('ctrl+shift+t')).toEqual({ modifiers: new Set(['ctrl', 'shift']), key: 't' });
    expect(parseChord('GUI+Alt+F4')).toEqual({ modifiers: new Set(['win', 'alt']), key: 'F4' });
    expect(parseChord('cmd+tab').modifiers).toEqual(new Set(['win']));
    expect(parseChord('pagedown')).toEqual({ modifiers: new Set(), key: 'pagedown' });
  });

  it('takes a keyboard HID code the Hub has a name for as that key', () => {
    expect(parseChord('HID:07:0017')).toEqual({ modifiers: new Set(), key: 't' });
    expect(parseChord('HID:07:0052').key).toBe('up');
    expect(parseChord('HID:07:003D').key).toBe('f4');
  });

  it('gives no key to a code that takes no modifiers', () => {
    for (const code of [
      'HID:0C:00E9',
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
  });

  it('reads a chord as the keys say it', () => {
    expect(chordLabel('ctrl+shift+t')).toBe('Ctrl+Shift+T');
    expect(chordLabel('alt+f4')).toBe('Alt+F4');
    expect(chordLabel('win+pagedown')).toBe('Win+pagedown');
    expect(chordLabel('t')).toBe('');
    expect(chordLabel('HID:0C:00E9')).toBe('');
  });
});
