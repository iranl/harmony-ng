import type { BannerTone } from '../../lib/components/Banner.svelte';
import type { MessageKey } from '../../lib/i18n/index.svelte';
import type { HubConnectionState } from '../../lib/services/hub.svelte';

/** What the connection banner shows (docs/UI_INVENTORY.md 2.2.08); null: no banner. */
export interface ConnectionView {
  tone: BannerTone;
  messageKey: MessageKey;
  /** Offers Retry. */
  retry: boolean;
  /** Retry was pressed and the Hub is being asked again. */
  busy: boolean;
}

/**
 * The banner for a connection state. A connection that takes longer than the grace period says
 * so; an unreachable Hub offers Retry, which stays on screen, busy, while the Hub is asked again.
 * Signed out shows the sign-in card instead.
 */
export function connectionView(
  connection: HubConnectionState,
  connectingVisible: boolean,
  retrying: boolean,
): ConnectionView | null {
  const unreachable = { tone: 'error', messageKey: 'errors.hub_unreachable', retry: true } as const;
  if (connection === 'unreachable') return { ...unreachable, busy: false };
  if (connection !== 'connecting') return null;
  if (retrying) return { ...unreachable, busy: true };
  return connectingVisible
    ? { tone: 'warning', messageKey: 'connection.connecting', retry: false, busy: false }
    : null;
}
