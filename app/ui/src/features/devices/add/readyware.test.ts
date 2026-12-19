import { describe, expect, it } from 'vitest';
import { readReadyWare, readyWareCode, readyWareFinder, ReadyWareError } from './readyware';

const PRONTO = '0000 006d 0002 0000 0010 0020 0030 0040';

describe('readyWareFinder', () => {
  it('opens Remote Finder on the search text, or on its own', () => {
    expect(readyWareFinder('  Sony KDL ')).toBe(
      'https://readyware.net/signal-editor.html?q=Sony%20KDL#finder',
    );
    expect(readyWareFinder(' ')).toBe('https://readyware.net/signal-editor.html#finder');
  });
});

describe('readyWareCode', () => {
  it('takes learned, modulated Pronto, upper case, under a trimmed name', () => {
    expect(readyWareCode(' Power ', PRONTO)).toEqual({
      name: 'Power',
      code: PRONTO.toUpperCase(),
      detail: 'Pronto',
    });
  });

  it('refuses other codes and names the Hub would not keep', () => {
    expect(readyWareCode('Power', '0100 006D 0002 0000 0010 0020 0030 0040')).toBeNull();
    expect(readyWareCode('Power', '0000 0000 0002 0000 0010 0020 0030 0040')).toBeNull();
    expect(readyWareCode('Power', '0000 006D 0002 0000 0010 0020 0030')).toBeNull();
    expect(readyWareCode('Power', '0000 006D 0002 0000 0010 0000 0030 0040')).toBeNull();
    expect(readyWareCode('<b>', PRONTO)).toBeNull();
    expect(readyWareCode('', PRONTO)).toBeNull();
    expect(readyWareCode(7, PRONTO)).toBeNull();
  });
});

describe('readReadyWare', () => {
  it('reads a batch export, skipping repeated names and unusable entries', () => {
    const text = JSON.stringify({
      commands: [
        { name: 'Power', raw: PRONTO },
        { name: 'power', raw: PRONTO },
        { name: 'Wifi', raw: 'not ir' },
        { name: 'Mute', raw: PRONTO },
      ],
    });
    const found = readReadyWare(text);
    expect(found.commands.map((each) => each.name)).toEqual(['Power', 'Mute']);
    expect(found.skipped).toBe(2);
  });

  it('reads an export of one command', () => {
    expect(readReadyWare(JSON.stringify({ name: 'Power', raw: PRONTO })).commands).toHaveLength(1);
  });

  it('refuses text that is not an export, or has no infrared command', () => {
    const key = (text: string) => {
      try {
        readReadyWare(text);
      } catch (failure) {
        return failure instanceof ReadyWareError ? failure.key : 'other';
      }
      return 'read';
    };
    expect(key('nope')).toBe('command_add.readyware_not_json');
    expect(key('[1]')).toBe('command_add.readyware_not_json');
    expect(key(JSON.stringify({ commands: [{ name: 'x', raw: '' }] }))).toBe(
      'command_add.readyware_none',
    );
  });
});
