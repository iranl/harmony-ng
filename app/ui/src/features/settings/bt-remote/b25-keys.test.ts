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

describe('Bluetooth key groups', () => {
  it('includes every key hub_btstack reports exactly once', () => {
    const reported = new Set([
      ...[...source.matchAll(/case 0x[0-9A-F]+: return "([a-z0-9_]+)";/g)].map((match) => match[1]),
      ...[...table.matchAll(/\{0x[0-9A-F]{4}, "([a-z0-9_]+)"\}/g)].map((match) => match[1]),
    ]);
    const ids = BT_KEYS.map((key) => key.id);
    expect(new Set(ids).size).toBe(ids.length);
    expect([...reported].sort()).toEqual([...ids].sort());
    expect(BT_KEYS.every((key) => key.nameKey || key.text)).toBe(true);
  });

  it('knows every Consumer usage hub_btstack has a name for, in its order', () => {
    const named = [...table.matchAll(/\{0x([0-9A-F]{4}), "([a-z0-9_]+)"\}/g)];
    expect(named.length).toBeGreaterThan(0);
    expect(CONSUMER_NAMES).toEqual(named.map(([, usage, name]) => [parseInt(usage, 16), name]));
    expect(source).toContain('"consumer_0x%04x"');
  });
});
