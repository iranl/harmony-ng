import { t } from '../../lib/i18n/index.svelte';
import type { RolledBackUpdate } from '../../lib/services/types';
import type { UpdateOffer } from '../../lib/services/update';

/** The offer in the user's words, for the banner and the Hub page. */
export function offerMessage(offer: UpdateOffer): string {
  switch (offer.kind) {
    case 'repair':
      return t(offer.incomplete ? 'update.repair_incomplete' : 'update.repair');
    case 'update':
      return t(offer.releaseUrl ? 'update.bundle_only' : 'update.available', {
        version: offer.version,
      });
    case 'nextMajor':
      return t('update.next_major', { version: offer.version });
  }
}

/** What happened when the Hub went back from an update by itself. */
export function rolledBackMessage({ version, to }: RolledBackUpdate): string {
  return t('update.rolled_back', { version, to });
}

const ROLL_BACK_REASONS = [
  'hub_daemon',
  'hub_rf',
  'hub_btstack',
  'restarts',
  'starts',
  'files',
] as const;

/** Why it did, in the user's words. */
export function rolledBackReason({ reason }: RolledBackUpdate): string {
  const known = ROLL_BACK_REASONS.find((each) => each === reason);
  return t(known ? `update.rolled_back_${known}` : 'update.rolled_back_unknown');
}

/** Whether the settings changed since the update were lost: not for `files`, as it never ran. */
export function rolledBackLostSettings({ reason }: RolledBackUpdate): boolean {
  return reason !== 'files';
}

/** A release page opens outside the app: it is GitHub's, not the Hub's. */
export function openReleasePage(url: string): void {
  window.open(url, '_blank', 'noopener');
}
