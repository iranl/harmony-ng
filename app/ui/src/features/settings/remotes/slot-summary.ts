import { formatNumber, t } from '../../../lib/i18n/index.svelte';
import { batteryReport, slotKind } from '../../../lib/services/rf-status';
import type { RfSlot } from '../../../lib/services/types';

/** The remote's product name, which the Hub knows once the remote has reported it. */
export function remoteName(slot: RfSlot): string {
  return slot.model_name ?? t('rf.unknown_remote');
}

/**
 * "Harmony Elite · 87% · in sync" (docs/UI_DESIGN.md 7.6): the caller's label, then the battery
 * and the sync of a touchscreen remote; a remote without a screen reports neither.
 */
export function slotSummary(slot: RfSlot, label: string): string {
  if (slotKind(slot) !== 'screen') return label;
  const battery = batteryReport(slot);
  return [
    label,
    battery && formatNumber(battery.percent / 100, { style: 'percent' }),
    t(slot.in_sync === false ? 'status.sync_pending' : 'status.in_sync'),
  ]
    .filter(Boolean)
    .join(' · ');
}

/** "Slot 1 · Harmony Elite", "Slot 2 · Empty": a slot in a list of slots. */
export function slotLabel(slot: RfSlot): string {
  return `${t('rf.slot', { slot: slot.slot })} · ${slot.active ? remoteName(slot) : t('rf.empty')}`;
}
