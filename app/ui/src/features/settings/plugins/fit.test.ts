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
});

describe('pluginStorageFit', () => {
  it('returns fits when unpacked_bytes + 256 KiB reserve equals or is below free_bytes', () => {
    const exactFree = 500_000 + PLUGIN_FLASH_RESERVE_BYTES;
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, storageWithFree(exactFree))).toBe('fits');
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, storageWithFree(exactFree + 1))).toBe(
      'fits',
    );
  });

  it('returns needs_space when unpacked_bytes + 256 KiB reserve exceeds free_bytes', () => {
    const oneByteShort = 500_000 + PLUGIN_FLASH_RESERVE_BYTES - 1;
    expect(pluginStorageFit({ unpacked_bytes: 500_000 }, storageWithFree(oneByteShort))).toBe(
      'needs_space',
    );
    expect(pluginStorageFit({ unpacked_bytes: 1 }, storageWithFree(0))).toBe('needs_space');
  });

  it('returns unknown when unpacked_bytes or storage is missing or invalid', () => {
    const storage = storageWithFree(4_000_000);
    expect(pluginStorageFit({}, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 0 }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: -1024 }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: Number.NaN }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: Number.POSITIVE_INFINITY }, storage)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, null)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, undefined)).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, storageWithFree(-1))).toBe('unknown');
    expect(pluginStorageFit({ unpacked_bytes: 100_000 }, storageWithFree(Number.NaN))).toBe(
      'unknown',
    );
  });
});
