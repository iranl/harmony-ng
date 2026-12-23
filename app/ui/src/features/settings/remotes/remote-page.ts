import { isRemote, rfSlots } from '../../../lib/services/rf-status';
import { appStorage } from '../../../lib/services/storage';
import type { RfSlot, RfStatus } from '../../../lib/services/types';
import { OFF_ID } from './binding-source';

/** The remotes' page (docs/UI_DESIGN.md 7.6): its addresses, and the remote it opens on. */

const LAST_SLOT_KEY = 'remotes.last-slot';

/** The page on a remote's keys in an activity, or on Off. */
export function buttonsPath(slot: number | string, activityId = OFF_ID): string {
  const activity = activityId === OFF_ID ? '' : `/${encodeURIComponent(activityId)}`;
  return `/settings/remotes/${slot}/buttons${activity}`;
}

export function rememberSlot(slot: number): void {
  appStorage().set(LAST_SLOT_KEY, String(slot));
}

/** The remote to open when none is named: the last one edited, else the first; none unpaired. */
export function remoteToEdit(status: RfStatus | null | undefined): RfSlot | undefined {
  const remotes = rfSlots(status ?? null).filter(isRemote);
  const last = Number(appStorage().get(LAST_SLOT_KEY));
  return remotes.find(({ slot }) => slot === last) ?? remotes[0];
}
