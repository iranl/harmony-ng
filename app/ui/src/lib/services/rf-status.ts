import type { RfBattery, RfLink, RfOtaState, RfSlot, RfStatus } from './types';

/**
 * What the Remotes page and the banners read from the RF status (docs/API.md 7.1): slots, battery,
 * sync and the RF firmware update. Pure functions; the components translate the result.
 */

/** The Hub's remote slots (payload/source/remote_slots.h). */
export const RF_SLOT_COUNT = 6;

/** An RF address the radio reported; `None` or zeros before it is known. */
export function hasAddress(address: string | undefined): address is string {
  return Boolean(address && address !== 'None' && !/^0+$/.test(address));
}

/** Every slot in slot order, a missing one empty: a stopped `hub_rf` reports two. */
export function rfSlots(status: RfStatus | null): RfSlot[] {
  return Array.from(
    { length: RF_SLOT_COUNT },
    (_, index) =>
      status?.slots.find((slot) => slot.slot === index + 1) ?? {
        slot: index + 1,
        active: false,
      },
  );
}

/**
 * `screen`: a touchscreen remote, with settings, firmware and battery; `screenless`: a Companion
 * or Smart Control, which only sends keys.
 */
export type SlotKind = 'empty' | 'screen' | 'screenless';

export function slotKind(slot: RfSlot): SlotKind {
  if (!slot.active) return 'empty';
  return slot.has_screen === false ? 'screenless' : 'screen';
}

/** A paired remote: the Harmony USB dongle (0x880E) pairs into a slot too, but is not one. */
export function isRemote(slot: RfSlot): boolean {
  return slot.active && slot.model !== 'usb_dongle';
}

/** The last battery report, or null before the first one (the block is then a placeholder). */
export function batteryReport(slot: RfSlot): RfBattery | null {
  const battery = slot.battery;
  if (!battery || (battery.reported_at === null && battery.percent === 0)) return null;
  return battery;
}

/** How long ago the remote was last heard, in the largest whole unit; null before the first frame. */
export function lastSeenAgo(
  seconds: number,
): { value: number; unit: 'second' | 'minute' | 'hour' | 'day' } | null {
  if (seconds < 0) return null;
  if (seconds < 60) return { value: seconds, unit: 'second' };
  if (seconds < 3600) return { value: Math.floor(seconds / 60), unit: 'minute' };
  if (seconds < 86400) return { value: Math.floor(seconds / 3600), unit: 'hour' };
  return { value: Math.floor(seconds / 86400), unit: 'day' };
}

/** Acknowledged sends in percent, or null before the first one. */
export function ackPercent(link: RfLink): number | null {
  return link.acked_sent > 0 ? Math.round((link.acked_ok * 100) / link.acked_sent) : null;
}

export type OtaPhase = 'idle' | 'preparing' | 'sending' | 'installing' | 'failed';

export interface OtaView {
  phase: OtaPhase;
  /** The slot being updated; 0 when idle. */
  slot: number;
  sentChunks: number;
  totalChunks: number;
  /** Sent share in whole percent, by chunks as the remote counts them. */
  percent: number;
  sentKb: number;
  totalKb: number;
  /** The Hub's reason, untranslated, when the update failed. */
  error: string;
}

const OTA_PHASES: Record<RfOtaState['status'], OtaPhase> = {
  [-1]: 'failed',
  0: 'idle',
  1: 'sending',
  2: 'installing',
  3: 'preparing',
};

/**
 * The RF update as the status gives it. After a transfer the Hub stays on "installing" (status 2)
 * until hub_rf restarts: the install is over once the remote no longer has the update offered,
 * which it reports with its new version.
 */
export function otaView(status: RfStatus | null): OtaView {
  const ota = status?.ota;
  let phase = ota?.in_progress ? 'sending' : (OTA_PHASES[ota?.status ?? 0] ?? 'idle');
  if (phase === 'installing') {
    const target = status?.slots.find((slot) => slot.slot === ota?.slot);
    if (target?.ota_available !== true) phase = 'idle';
  }
  const sentChunks = ota?.sent_chunks ?? 0;
  const totalChunks = ota?.total_chunks ?? 0;
  return {
    phase,
    slot: phase === 'idle' ? 0 : (ota?.slot ?? 0),
    sentChunks,
    totalChunks,
    percent: totalChunks > 0 ? Math.round((sentChunks * 100) / totalChunks) : 0,
    sentKb: Math.round((ota?.sent_bytes ?? 0) / 1024),
    totalKb: Math.round((ota?.total_bytes ?? 0) / 1024),
    // While preparing, the Hub puts "Preparing OTA update..." there: not an error.
    error: phase === 'failed' ? (ota?.error ?? '') : '',
  };
}

/**
 * While a remote receives its firmware, the Hub refuses every other RF action (409): pair, unpair,
 * wake, sleep, pull and push of settings.
 */
export function rfActionsLocked(status: RfStatus | null): boolean {
  return status?.ota?.in_progress === true;
}

/** One update at a time: a second start is refused from the download on. */
export function updateLocked(status: RfStatus | null): boolean {
  const phase = otaView(status).phase;
  return phase === 'preparing' || phase === 'sending';
}

/** `usb`: a remote older than 2.4.0, which installs one update over USB before RF works.
 *  `kernel6`: a remote on its original kernel, which needs to be switched to Linux 6.18 over USB first. */
export type UpdateOffer = 'none' | 'available' | 'usb' | 'kernel6';

export function updateOffer(slot: RfSlot): UpdateOffer {
  if (slotKind(slot) !== 'screen') return 'none';
  if (slot.needs_kernel6 === true) return 'kernel6';
  if (slot.needs_usb === true) return 'usb';
  return slot.ota_available === true ? 'available' : 'none';
}

/**
 * The remote reports only three version fields over RF (payload/source/rf_sync.c): a development
 * build installed over USB shows as its release, and the Hub, on a development build itself,
 * offers its image because the versions differ. True when the remote's report is exactly the
 * first three fields of the Hub's development version: the remote may already run that build.
 */
export function mayRunHubBuild(slot: RfSlot, hubVersion: string | undefined): boolean {
  const fields = hubVersion?.replace(/^v/, '').split('.') ?? [];
  if (fields.length < 4 || slot.ota_sent) return false;
  return slot.sw_version === fields.slice(0, 3).join('.');
}

/** The remotes waiting for a settings push: null for none, 0 for every remote, else a slot. */
export function pendingPushTarget(status: RfStatus | null): number | null {
  if (!status?.running || !status.sync_pending) return null;
  const slot = status.sync_pending_slot ?? 0;
  return Number.isInteger(slot) && slot >= 1 && slot <= RF_SLOT_COUNT ? slot : 0;
}
