import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { BT_KEYS } from './bt-layouts';

describe('Bluetooth key groups', () => {
  it('includes every key hub_btstack reports exactly once', () => {
    const source = readFileSync(
      resolve(process.cwd(), '../../payload/source/hub_btstack/bt_remote.c'),
      'utf8',
    );
    const table = source.match(/k_consumer_btns\[\]\s*=\s*\{([\s\S]*?)\n\};/)?.[1] ?? '';
    const reported = new Set([
      ...[...source.matchAll(/case 0x[0-9A-F]+: return "([a-z0-9_]+)";/g)].map((match) => match[1]),
      ...[...table.matchAll(/\{0x[0-9A-F]{4}, "([a-z0-9_]+)"\}/g)].map((match) => match[1]),
    ]);
    const ids = BT_KEYS.map((key) => key.id);
    expect(new Set(ids).size).toBe(ids.length);
    expect([...reported].sort()).toEqual([...ids].sort());
    expect(BT_KEYS.every((key) => key.nameKey || key.text)).toBe(true);
  });
});
