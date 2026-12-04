import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { B25_KEYS } from './b25-keys';

describe('B25_KEYS', () => {
  it('has the 38 keys of the remote, each once', () => {
    const ids = B25_KEYS.map((key) => key.id);
    expect(ids).toHaveLength(38);
    expect(new Set(ids).size).toBe(38);
  });

  it('names each key as hub_btstack reports it', () => {
    // Its tables turn the remote's reports into these names, which the map file keys. They name
    // other remotes' keys too (a Homatics BIG's), which this picture does not have.
    const source = readFileSync(
      resolve(process.cwd(), '../../payload/source/hub_btstack/bt_remote.c'),
      'utf8',
    );
    const reported = [...source.matchAll(/case 0x[0-9A-F]+: return "([a-z0-9_]+)";/g)].map(
      (match) => match[1],
    );
    expect(reported).toEqual(expect.arrayContaining(B25_KEYS.map((key) => key.id)));
  });

  it('keeps every key inside the picture', () => {
    for (const { id, box } of B25_KEYS) {
      const [left, top, width, height] = box;
      expect(left + width, id).toBeLessThanOrEqual(100);
      expect(top + height, id).toBeLessThanOrEqual(100);
    }
  });
});
