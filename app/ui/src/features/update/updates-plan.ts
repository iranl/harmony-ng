import { compareVersions, marketplaceOffer } from '../../lib/services/plugins';
import {
  batteryReport,
  hubRelease,
  isRemote,
  slotKind,
  updateOffer,
} from '../../lib/services/rf-status';
import type {
  HubUpdateStatus,
  InstalledPlugin,
  MarketplacePlugin,
  RfSlot,
  RfStatus,
} from '../../lib/services/types';
import {
  isRolledBack,
  plainVersion,
  updateOffer as hubOffer,
  type UpdateOffer,
} from '../../lib/services/update';

/**
 * What the Updates screen offers (docs/UI_DESIGN.md 10.2, Updates in order): the Hub first, then
 * the remotes, then the plugins. A remote receives the firmware of the Hub's own version and a
 * plugin is built for it, so both wait while the Hub has an update to install. Pure: the screen
 * and its store translate the result.
 */

/** The battery a remote needs for an RF update; the remote refuses one below it. */
export const OTA_MIN_BATTERY = 40;

/**
 * - `ready`: can be updated now;
 * - `locked`: waits for the Hub's update;
 * - `skipped`: cannot be updated from here, for `reason`: `battery` (below 40%), `usb` (one
 *   update over USB first), `kernel6` (Linux 6.18 over USB first), `bundle` (a Hub release that
 *   installs with the release bundle only), `sign_in` (plugins install with sign-in on only),
 *   `rolled_back` (the Hub went back from that version by itself: only its own Retry tries again).
 */
export type ItemState =
  | { kind: 'ready' }
  | { kind: 'locked' }
  | {
      kind: 'skipped';
      reason: 'battery' | 'usb' | 'kernel6' | 'bundle' | 'sign_in' | 'rolled_back';
    };

interface ItemBase {
  /** `hub`, `remote:<slot>`, `plugin:<id>`: also the key of the item's result. */
  key: string;
  current: string;
  /** The version the update installs. */
  available: string;
  state: ItemState;
}

export interface HubItem extends ItemBase {
  kind: 'hub';
  offer: UpdateOffer;
}

export interface RemoteItem extends ItemBase {
  kind: 'remote';
  slot: RfSlot;
}

export interface PluginItem extends ItemBase {
  kind: 'plugin';
  entry: MarketplacePlugin;
  /** The same release, built for this Hub: the installed build is for another platform. */
  rebuild: boolean;
}

export type UpdateItem = HubItem | RemoteItem | PluginItem;

/**
 * A Hub offer that must be installed before the rest. Another major version, or one the Hub went
 * back from, holds nothing: the remotes and the plugins follow the version that runs.
 */
export function hubPending(offer: UpdateOffer | null): boolean {
  return offer !== null && offer.kind !== 'nextMajor' && !isRolledBack(offer);
}

export function hubItem(status: HubUpdateStatus | null): HubItem | null {
  const offer = hubOffer(status);
  if (!offer) return null;
  const bundle = offer.kind !== 'repair' && offer.releaseUrl !== null;
  return {
    kind: 'hub',
    key: 'hub',
    current: plainVersion(status?.current_version),
    available: offer.version,
    offer,
    state: bundle
      ? { kind: 'skipped', reason: 'bundle' }
      : isRolledBack(offer)
        ? { kind: 'skipped', reason: 'rolled_back' }
        : { kind: 'ready' },
  };
}

function remoteState(slot: RfSlot, locked: boolean): ItemState | null {
  switch (updateOffer(slot)) {
    case 'kernel6':
      return { kind: 'skipped', reason: 'kernel6' };
    case 'usb':
      return { kind: 'skipped', reason: 'usb' };
    case 'available': {
      if (locked) return { kind: 'locked' };
      const battery = batteryReport(slot);
      return battery && !battery.charging && battery.percent < OTA_MIN_BATTERY
        ? { kind: 'skipped', reason: 'battery' }
        : { kind: 'ready' };
    }
    default:
      return null;
  }
}

/** The touchscreen remotes with an update offered, in slot order. */
export function remoteItems(
  rf: Pick<RfStatus, 'slots'> | null,
  hubVersion: string,
  locked: boolean,
): RemoteItem[] {
  return (rf?.slots ?? [])
    .filter((slot) => isRemote(slot) && slotKind(slot) === 'screen')
    .flatMap((slot) => {
      const state = remoteState(slot, locked);
      return state
        ? [
            {
              kind: 'remote' as const,
              key: `remote:${slot.slot}`,
              current: slot.sw_version ?? '',
              available: hubRelease(hubVersion),
              slot,
              state,
            },
          ]
        : [];
    })
    .sort((a, b) => a.slot.slot - b.slot.slot);
}

/**
 * The installed plugins the catalog has an update for, the newest entry of each when several
 * repositories carry it, in name order.
 */
export function pluginItems(
  installed: readonly InstalledPlugin[],
  catalog: readonly MarketplacePlugin[],
  locked: boolean,
  canInstall: boolean,
): PluginItem[] {
  const newest = new Map<string, { entry: MarketplacePlugin; plugin: InstalledPlugin }>();
  for (const entry of catalog) {
    const plugin = installed.find((each) => each.id === entry.id);
    if (!entry.download_url || marketplaceOffer(entry, plugin).kind !== 'update') continue;
    const known = newest.get(entry.id);
    if (!known || compareVersions(known.entry.version ?? '', entry.version ?? '') < 0) {
      newest.set(entry.id, { entry, plugin: plugin! });
    }
  }
  const state: ItemState = locked
    ? { kind: 'locked' }
    : canInstall
      ? { kind: 'ready' }
      : { kind: 'skipped', reason: 'sign_in' };
  return [...newest.values()]
    .map(({ entry, plugin }) => ({
      kind: 'plugin' as const,
      key: `plugin:${entry.id}`,
      current: plugin.version,
      available: entry.version ?? '',
      entry,
      rebuild: compareVersions(plugin.version, entry.version ?? '') === 0,
      state,
    }))
    .sort((a, b) => (a.entry.name ?? a.entry.id).localeCompare(b.entry.name ?? b.entry.id));
}

/** The steps "Update all" runs, in order: the ready items only. */
export function runOrder(items: readonly UpdateItem[]): UpdateItem[] {
  const rank = { hub: 0, remote: 1, plugin: 2 } as const;
  return items
    .filter((item) => item.state.kind === 'ready')
    .sort((a, b) => rank[a.kind] - rank[b.kind]);
}
