import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { BT_KEYS } from './bt-layouts';
import { CONSUMER_NAMES } from './consumer-keys';

const source = readFileSync(
  resolve(process.cwd(), '../../payload/source/hub_btstack/bt_remote.c'),
  'utf8',
);
const table = source.match(/k_consumer_btns\[\]\s*=\s*\{([\s\S]*?)\n\};/)?.[1] ?? '';
/** The table's entries as [usage, name], however they are spaced and whatever the case of the hex. */
const entries = [...table.matchAll(/\{\s*0x([0-9A-Fa-f]+)\s*,\s*"([^"]+)"\s*\}/g)].map(
  ([, usage, name]): [number, string] => [parseInt(usage, 16), name],
);

describe('Bluetooth key groups', () => {
  it('reads every entry of the Consumer table', () => {
    expect(entries.length).toBeGreaterThan(0);
    // One written in a form the pattern misses fails here instead of being skipped.
    expect(entries.length).toBe(table.match(/\{/g)?.length);
  });

  it('includes every key hub_btstack reports exactly once', () => {
    const reported = new Set([
      ...[...source.matchAll(/case 0x[0-9A-F]+: return "([a-z0-9_]+)";/g)].map((match) => match[1]),
      ...entries.map(([, name]) => name),
    ]);
    const ids = BT_KEYS.map((key) => key.id);
    expect(new Set(ids).size).toBe(ids.length);
    expect([...reported].sort()).toEqual([...ids].sort());
    expect(BT_KEYS.every((key) => key.nameKey || key.text)).toBe(true);
  });

  it('knows every Consumer usage hub_btstack has a name for, in its order', () => {
    expect(CONSUMER_NAMES).toEqual(entries);
    expect(source).toContain('"consumer_0x%04x"');
  });
});
