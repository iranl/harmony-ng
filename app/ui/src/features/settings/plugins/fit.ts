import type { MarketplacePlugin, PluginStorage } from '../../../lib/services/types';

/**
 * Headroom reserved on Hub flash alongside an unpacked plugin (matches the
 * 256 KiB reserve enforced by `plugin_mgr.c`).
 */
export const PLUGIN_FLASH_RESERVE_BYTES = 256 * 1024;

export type PluginFit = 'fits' | 'needs_space' | 'unknown';

/**
 * Estimate whether a marketplace plugin fits in the Hub's reported free flash
 * space. Returns `'unknown'` whenever `unpacked_bytes` or `storage.free_bytes`
 * is absent or invalid so missing metadata never blocks installation.
 */
export function pluginStorageFit(
  entry: Pick<MarketplacePlugin, 'unpacked_bytes'>,
  storage: PluginStorage | null | undefined,
): PluginFit {
  const unpacked = entry.unpacked_bytes;
  const free = storage?.free_bytes;
  if (
    typeof unpacked !== 'number' ||
    !Number.isFinite(unpacked) ||
    unpacked <= 0 ||
    typeof free !== 'number' ||
    !Number.isFinite(free) ||
    free < 0
  ) {
    return 'unknown';
  }
  return unpacked + PLUGIN_FLASH_RESERVE_BYTES <= free ? 'fits' : 'needs_space';
}
