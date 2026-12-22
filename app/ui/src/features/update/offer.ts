import { t } from '../../lib/i18n/index.svelte';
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

/** A release page opens outside the app: it is GitHub's, not the Hub's. */
export function openReleasePage(url: string): void {
  window.open(url, '_blank', 'noopener');
}
