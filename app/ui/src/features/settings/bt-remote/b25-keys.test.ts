import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { B25_KEYS, BT_KEYS, OTHER_KEYS } from './b25-keys';
import { groups, pictures, pictureLayout } from './bt-layouts';

describe('B25_KEYS', () => {
  it('has the 38 keys of the remote, each once', () => {
    const ids = B25_KEYS.map((key) => key.id);
    expect(ids).toHaveLength(38);
    expect(new Set(ids).size).toBe(38);
  });

  it('has every key hub_btstack reports, on the picture or under it, each once', () => {
    // Its tables turn the remote's reports into these names, which the map file keys. They name
    // other remotes' keys too (the Homatics BIG's, the BuzzTV BT-350's): those are listed under
    // the picture.
    const source = readFileSync(
      resolve(process.cwd(), '../../payload/source/hub_btstack/bt_remote.c'),
      'utf8',
    );
    const reported = new Set(
      [...source.matchAll(/case 0x[0-9A-F]+: return "([a-z0-9_]+)";/g)].map((match) => match[1]),
    );
    const ids = BT_KEYS.map((key) => key.id);
    expect(new Set(ids).size).toBe(ids.length);
    expect([...reported].sort()).toEqual([...ids].sort());
    expect(OTHER_KEYS.every((key) => key.nameKey)).toBe(true);
  });

  it('keeps every key inside the picture', () => {
    for (const { id, box } of B25_KEYS) {
      const [left, top, width, height] = box;
      expect(left + width, id).toBeLessThanOrEqual(100);
      expect(top + height, id).toBeLessThanOrEqual(100);
    }
  });
});

describe('Bluetooth key layouts', () => {
  const expected = BT_KEYS.map((k) => k.id).sort();
  it.each([...pictures.map((p) => p.value), 'plain'])('offers each key once for %s', (model) => {
    const { keys, remaining } = pictureLayout(model);
    expect([...keys, ...remaining].map((k) => k.id).sort()).toEqual(expected);
    if (model === 'plain') expect(keys).toHaveLength(0);
    if (model === 'buzz') expect(keys.map((k) => k.id)).toContain('faves');
    if (model === 'onn') expect(keys.map((k) => k.id)).toContain('profile');
  });
  it('offers each key once across the groups', () => {
    expect(groups.flatMap((g) => g.keys.map((k) => k.id)).sort()).toEqual(expected);
  });
});
