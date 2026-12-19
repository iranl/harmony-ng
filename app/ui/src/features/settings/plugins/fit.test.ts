import { describe, expect, it } from 'vitest';
import type { PluginStorage } from '../../../lib/services/types';
import { PLUGIN_FLASH_RESERVE_BYTES, pluginStorageFit } from './fit';

const storageWithFree = (free_bytes: number): PluginStorage => ({
  total_bytes: 10_000_000,
  free_bytes,
  used_bytes: Math.max(0, 10_000_000 - free_bytes),
  total_formatted: '9.5 MB',
  free_formatted: `${free_bytes} B`,
  used_formatted: '0 B',
  reserve_bytes: PLUGIN_FLASH_RESERVE_BYTES,
});

describe('pluginStorageFit', () => {
  it('returns fits when unpacked_bytes + reserve equals or is below free_bytes', () => {
    const exactFree = 500_000 + PLUGIN_FLASH_RESERVE_BYTES;
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, storageWithFree(exactFree))).toBe('fits');
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, storageWithFree(exactFree + 1))).toBe(
      'fits',
    );
    expect(
      pluginStorageFit({ unpacked_bytes: 0 }, storageWithFree(PLUGIN_FLASH_RESERVE_BYTES)),
    ).toBe('fits');
  });

  it('returns needs_space when unpacked_bytes + reserve exceeds free_bytes', () => {
    const oneByteShort = 500_000 + PLUGIN_FLASH_RESERVE_BYTES - 1;
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, storageWithFree(oneByteShort))).toBe(
      'needs_space',
    );
    expect(pluginStorageFit({ unpacked_bytes: 0 }, storageWithFree(0))).toBe('needs_space');
  });

  it('uses Hub-reported reserve_bytes and #561 reuse_unchanged / update_window_bytes', () => {
    const base = storageWithFree(300_000);
    expect(
      pluginStorageFit({ unpacked_bytes: 200_000 }, { ...base, reserve_bytes: 64 * 1024 }),
    ).toBe('fits');
    expect(
      pluginStorageFit(
        { unpacked_bytes: 2_000_000 },
        {
          ...base,
          reserve_bytes: 256 * 1024,
          reuse_unchanged: true,
          update_window_bytes: 32 * 1024,
        },
        { mode: 'update' },
      ),
    ).toBe('fits');
    expect(
      pluginStorageFit(
        { unpacked_bytes: 2_000_000 },
        {
          ...base,
          reserve_bytes: 256 * 1024,
          reuse_unchanged: true,
          update_window_bytes: 64 * 1024,
        },
        { mode: 'update' },
      ),
    ).toBe('needs_space');
    expect(
      pluginStorageFit(
        { unpacked_bytes: 2_000_000 },
        { ...base, reuse_unchanged: true },
        { mode: 'update' },
      ),
    ).toBe('unknown');
  });

  it('returns unknown on older Hubs that omit reserve_bytes (unsafe next stand-in unpacked_bytes)', () => {
    const legacyStorage: PluginStorage = { ...storageWithFree(100_000), reserve_bytes: undefined };
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, legacyStorage)).toBe('unknown');
  });

  it('returns unknown when unpacked_bytes or storage is missing or not a non-negative integer', () => {
    const storage = storageWithFree(4_000_000);
    expect(pluginStorageFit({}, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 1.5 }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: -1024 }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: Number.NaN }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: Number.POSITIVE_INFINITY }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, null)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, undefined)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, storageWithFree(-1))).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, storageWithFree(1.5))).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, storageWithFree(Number.NaN))).toBe(
      'unknown',
    );
  });
});
