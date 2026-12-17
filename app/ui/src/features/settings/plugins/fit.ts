import type { MarketplacePlugin, PluginStorage } from '../../../lib/services/types';

/**
 * Fallback headroom reserved on Hub flash alongside an unpacked plugin when
 * `storage.reserve_bytes` is absent (matches the 256 KiB reserve in `plugin_mgr.c`).
 */
export const PLUGIN_FLASH_RESERVE_BYTES = 256 * 1024;

export type PluginFit = 'fits' | 'needs_space' | 'unknown';

export interface PluginFitOptions {
  /** Whether the marketplace card is a fresh install or an update of an installed plugin. */
  mode?: 'install' | 'update';
}

const isNonNegativeInt = (n: unknown): n is number =>
  typeof n === 'number' && Number.isInteger(n) && n >= 0;

/**
 * Estimate whether a marketplace plugin fits on the Hub's plugin partition.
 *
 * Per `docs/PLUGINS.md`:
 * - `storage` covers the plugin partition only (not `/tmp` RAM), so callers
 *   should only warn on `'needs_space'` rather than promising an install will
 *   succeed.
 * - Older firmware (v3.1.2, v4.0.0 beta-3) keeps a top-level `unpacked_bytes`
 *   next to a `next` stand-in's `version` and `download_url`. Hubs that report
 *   `storage.reserve_bytes` (PR #561, after PR #570) also propagate/clear
 *   `unpacked_bytes` for `next` stand-ins, so we require `storage.reserve_bytes`
 *   before trusting a row's `unpacked_bytes`.
 * - On Hubs that report `reuse_unchanged` (PR #561), updates hard-link
 *   unchanged files and are checked against `update_window_bytes` when
 *   reported, or treated as `'unknown'` otherwise.
 */
export function pluginStorageFit(
  entry: Pick<MarketplacePlugin, 'unpacked_bytes'>,
  storage: PluginStorage | null | undefined,
  options: PluginFitOptions = {},
): PluginFit {
  const free = storage?.free_bytes;
  if (!isNonNegativeInt(free)) return 'unknown';

  const reserve = storage?.reserve_bytes;
  if (!isNonNegativeInt(reserve)) return 'unknown';

  if (options.mode === 'update' && storage?.reuse_unchanged) {
    const windowBytes = storage.update_window_bytes;
    if (!isNonNegativeInt(windowBytes)) return 'unknown';
    return windowBytes + reserve <= free ? 'fits' : 'needs_space';
  }

  const unpacked = entry.unpacked_bytes;
  if (!isNonNegativeInt(unpacked)) return 'unknown';
  return unpacked + reserve <= free ? 'fits' : 'needs_space';
}
