import { describe, expect, it } from 'vitest';
import { catalogMatch, catalogQueries, hasOwnPicture } from './catalog-match';
import type { OnlineIconItem } from './onlineCatalog';

const entry = (
  source: OnlineIconItem['source'],
  id: string,
  name: string,
  aliases?: string[],
): OnlineIconItem => ({ source, id, name, url: `https://example.com/${id}.svg`, aliases });

const catalog: OnlineIconItem[] = [
  entry('tv-logos', 'gb/playstation-tv', 'PlayStation'),
  entry('simple-icons', 'playstation', 'PlayStation'),
  entry('simple-icons', 'playstation5', 'PlayStation 5'),
  entry('simple-icons', 'xbox', 'Xbox'),
  entry('simple-icons', 'nvidia', 'NVIDIA'),
  entry('simple-icons', 'sonos', 'Sonos'),
  entry('simple-icons', 'netflix', 'Netflix'),
  entry('simple-icons', 'denon', 'Denon', ['Denon Electronics']),
  entry('simple-icons', 'samsungpay', 'Samsung Pay'),
];

describe('hasOwnPicture', () => {
  it('tells a stored picture from a keyword the app draws', () => {
    expect(hasOwnPicture('device_12345.png')).toBe(true);
    expect(hasOwnPicture('custom_tv.png')).toBe(true);
    expect(hasOwnPicture('bulb_on.png')).toBe(true);
    expect(hasOwnPicture('xbox.png')).toBe(false);
    expect(hasOwnPicture('generic.png')).toBe(false);
    expect(hasOwnPicture('xbox')).toBe(false);
    expect(hasOwnPicture(undefined)).toBe(false);
    expect(hasOwnPicture('')).toBe(false);
  });
});

describe('catalogMatch', () => {
  it('finds the brand of a keyword, a logo before a channel of that name', () => {
    expect(catalogMatch({ name: 'Game console', icon: 'ps.png' }, catalog)?.id).toBe(
      'playstation',
    );
    expect(catalogMatch({ name: 'Living room', icon: 'xbox' }, catalog)?.id).toBe('xbox');
    expect(catalogMatch({ name: 'SHIELD', icon: 'shield.png' }, catalog)?.id).toBe('nvidia');
  });

  it('falls back to the maker, the name and its first word, matched exactly', () => {
    expect(catalogMatch({ name: 'Denon' }, catalog)?.id).toBe('denon');
    expect(catalogMatch({ name: 'Denon Electronics' }, catalog)?.id).toBe('denon');
    expect(catalogMatch({ name: 'Denon AVR-X1600H' }, catalog)?.id).toBe('denon');
    expect(catalogMatch({ name: 'Receiver', manufacturer: 'Denon' }, catalog)?.id).toBe('denon');
    expect(catalogMatch({ name: 'Play Station' }, catalog)?.id).toBe('playstation');
    expect(catalogMatch({ name: 'Samsung' }, catalog)).toBeNull();
    expect(catalogMatch({ name: 'TV' }, catalog)).toBeNull();
  });

  it('leaves an item with a picture of its own', () => {
    expect(catalogMatch({ name: 'Xbox', icon: 'device_1.png' }, catalog)).toBeNull();
  });

  it('searches the keyword names before the item name', () => {
    expect(catalogQueries({ name: 'Console', icon: 'switch.png' })).toEqual([
      'nintendo switch',
      'nintendo',
      'console',
    ]);
    expect(catalogQueries({ name: 'Samsung TV', manufacturer: 'Samsung' })).toEqual([
      'samsung',
      'samsung tv',
    ]);
  });
});
