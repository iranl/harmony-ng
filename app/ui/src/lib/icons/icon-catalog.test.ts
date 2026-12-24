import { describe, expect, it } from 'vitest';
import {
  buildCatalog,
  countLabels,
  filterIcons,
  iconFileKey,
  iconFileLabel,
  iconTileDetail,
  isGuidFilename,
  loadStockIcons,
  stockCategory,
  type StockIcons,
} from './icon-catalog';

const stock: StockIcons = {
  'tv.png': ['Television / Smart TV', 'device'],
  'bulb_on.png': ['Light Bulb (On)', 'home', 'bulb_on'],
  'button_play.png': ['Play', 'commands'],
  'netflix.png': ['Netflix', 'activity', 'streaming'],
  'soundbar.png': ['Soundbar', 'activity'],
  'collapse.png': ['Collapse View', 'ui'],
  '12.png': ['12', 'other'],
};

describe('icon catalogue', () => {
  it('sorts the legacy categories as the legacy picker does', () => {
    expect(stockCategory('netflix.png', 'Netflix', 'activity')).toBe('activities');
    // Equipment among the activities, and names that say it, are devices.
    expect(stockCategory('soundbar.png', 'Soundbar', 'activity')).toBe('devices');
    expect(stockCategory('x.png', 'Gaming Monitor', 'other')).toBe('devices');
    expect(stockCategory('button_ok.png', 'OK')).toBe('commands');
    expect(stockCategory('12.png', '12', 'other')).toBe('commands');
    expect(stockCategory('bulb_on.png', 'Light Bulb (On)', 'home')).toBe('home');
    expect(stockCategory('collapse.png', 'Collapse View', 'ui')).toBe('settings');
    expect(stockCategory('unknown.png', 'Unknown')).toBe('settings');
  });

  it('names a file by its words, without the custom prefix or the extension', () => {
    expect(iconFileLabel('custom_my-kodi_box.png')).toBe('My kodi box');
    expect(iconFileLabel('assets/icons/bulb_on.png')).toBe('Bulb on');
    expect(iconFileKey('TV.PNG')).toBe(iconFileKey('tv'));
  });

  it('lists the uploaded icons first, then the stock ones by name, the served ones with an image', () => {
    const catalog = buildCatalog({
      stock,
      hubNames: ['tv.png', 'custom_kodi.png', 'extra_icon.png'],
      custom: [{ filename: 'custom_kodi.png', url: '/assets/icons/custom_kodi.png', size: 12 }],
      baseUrl: 'http://hub.example:8089/',
      revision: 7,
    });

    expect(catalog[0]).toEqual({
      key: 'custom_kodi.png',
      label: 'Kodi',
      category: 'custom',
      text: 'kodi custom_kodi.png custom',
      image: 'http://hub.example:8089/assets/icons/custom_kodi.png?v=7',
    });
    expect(catalog.map((icon) => icon.key)).toEqual([
      'custom_kodi.png',
      '12.png',
      'collapse.png',
      'extra_icon.png',
      'bulb_on.png',
      'netflix.png',
      'button_play.png',
      'soundbar.png',
      'tv.png',
    ]);
    const tv = catalog.find((icon) => icon.key === 'tv.png')!;
    expect(tv.image).toBe('http://hub.example:8089/assets/icons/tv.png');
    expect(tv.category).toBe('devices');
    // Not on this Hub: the app draws it.
    expect(catalog.find((icon) => icon.key === 'bulb_on.png')!.image).toBeUndefined();
    // On the Hub without a name in the stock set: named by its file.
    expect(catalog.find((icon) => icon.key === 'extra_icon.png')!.label).toBe('Extra icon');
  });

  it('escapes a file name in its address, on the Hub’s own origin', () => {
    const [icon] = buildCatalog({
      stock: {},
      hubNames: ['a b#.png'],
      custom: [],
      baseUrl: '',
      revision: 0,
    });

    expect(icon.image).toBe('/assets/icons/a%20b%23.png');
  });

  it('filters by category and by name, file name or search word, in any case', () => {
    const catalog = buildCatalog({ stock, hubNames: [], custom: [], baseUrl: '', revision: 0 });
    const keys = (category: Parameters<typeof filterIcons>[1], query: string) =>
      filterIcons(catalog, category, query).map((icon) => icon.key);

    expect(keys('home', '')).toEqual(['bulb_on.png']);
    expect(keys('all', '  STREAMING ')).toEqual(['netflix.png']);
    expect(keys('all', 'button_')).toEqual(['button_play.png']);
    expect(keys('commands', 'netflix')).toEqual([]);
    expect(keys('all', '')).toHaveLength(Object.keys(stock).length);
  });

  it('loads the stock set on demand: names, categories and words of the legacy picker', async () => {
    const icons = await loadStockIcons();

    expect(Object.keys(icons).length).toBeGreaterThan(600);
    expect(icons['bulb_on.png']).toEqual(['Light Bulb (On)', 'home']);
    // Named once in the file, with the other icons of its set.
    const vudu = '013A19AA-DFB1-40E8-80A3-773C7A0AE986';
    expect(icons[`${vudu}.png`]).toEqual(['Vudu (Large)', 'activity', 'movie streaming']);
    expect(icons[`${vudu}_small.png`]).toEqual(['Vudu', 'activity', 'movie streaming']);
    expect(icons[`${vudu}_smallon.png`]).toEqual(['Vudu (Active)', 'activity', 'movie streaming']);
    expect(
      Object.values(icons).every((entry) => !/[0-9a-f]{8}-[0-9a-f]{4}-/.test(entry[2] ?? '')),
    ).toBe(true);
  });

  it('counts the icons of each label, in any case', () => {
    const catalog = buildCatalog({
      stock: { 'play.png': ['Play'], 'button_play.png': ['PLAY'], 'tv.png': ['TV'] },
      hubNames: [],
      custom: [],
      baseUrl: '',
      revision: 0,
    });

    expect([...countLabels(catalog)].sort()).toEqual([
      ['play', 2],
      ['tv', 1],
    ]);
  });

  it('hides raw GUID filenames and only shows readable details for custom or duplicate labels', () => {
    expect(isGuidFilename('3AEBFA09-DE9A-46F5-86FB-AC5E585295FB_small.png')).toBe(true);
    expect(isGuidFilename('hopsmenu.png')).toBe(false);
    expect(
      iconTileDetail({
        key: '3AEBFA09-DE9A-46F5-86FB-AC5E585295FB_small.png',
        isCustom: false,
        duplicateLabel: true,
      }),
    ).toBeUndefined();
    expect(
      iconTileDetail({ key: 'hopsmenu.png', isCustom: false, duplicateLabel: false }),
    ).toBeUndefined();
    expect(iconTileDetail({ key: 'hopsmenu.png', isCustom: false, duplicateLabel: true })).toBe(
      'hopsmenu.png',
    );
    expect(iconTileDetail({ key: 'custom_kodi.png', isCustom: true, duplicateLabel: false })).toBe(
      'custom_kodi.png',
    );
  });
});
