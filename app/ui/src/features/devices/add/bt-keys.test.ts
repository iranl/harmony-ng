import { describe, expect, it } from 'vitest';
import { BT_KEY_GROUPS, BT_SUGGESTIONS, filterBtKeys } from './bt-keys';

describe('Bluetooth key catalogue', () => {
  const all = BT_KEY_GROUPS.flatMap(({ keys }) => keys);

  it('has each name and each code once, as the Hub takes them', () => {
    expect(new Set(all.map(({ name }) => name)).size).toBe(all.length);
    expect(new Set(all.map(({ code }) => code)).size).toBe(all.length);
    for (const { code } of all) expect(code).toMatch(/^(HID:(07|0C):[0-9A-F]{4}|PS3:[0-9A-F]{2})$/);
  });

  it('numbers 1 to 9 from usage 1E and 0 as 27', () => {
    const numbers = BT_KEY_GROUPS.find(({ id }) => id === 'numbers')?.keys ?? [];
    expect(numbers[0]).toEqual({ name: 'Number0', code: 'HID:07:0027' });
    expect(numbers[1]).toEqual({ name: 'Number1', code: 'HID:07:001E' });
    expect(numbers[9]).toEqual({ name: 'Number9', code: 'HID:07:0026' });
  });

  it('filters by name or code, case and accents aside, and drops empty groups', () => {
    expect(filterBtKeys('')).toHaveLength(BT_KEY_GROUPS.length);
    expect(filterBtKeys('volume')).toEqual([
      {
        id: 'audio',
        keys: [
          { name: 'VolumeUp', code: 'HID:0C:00E9' },
          { name: 'VolumeDown', code: 'HID:0C:00EA' },
        ],
      },
    ]);
    expect(filterBtKeys('ps3:5c').flatMap(({ keys }) => keys)).toEqual([
      { name: 'Triangle', code: 'PS3:5C' },
    ]);
    expect(filterBtKeys('  nothing  ')).toEqual([]);
  });

  it('takes its suggestions from the catalogue', () => {
    expect(BT_SUGGESTIONS.map(({ name }) => name)).toEqual([
      'PowerToggle',
      'Search',
      'Info',
      'PageUp',
      'PageDown',
      'ContextMenu',
    ]);
    for (const suggestion of BT_SUGGESTIONS) expect(all).toContainEqual(suggestion);
  });
});
