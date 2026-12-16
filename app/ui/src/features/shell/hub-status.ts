import type { ScreenStatus } from '../../lib/components/screen-status';
import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import type { HubConnectionState } from '../../lib/services/hub.svelte';

const STATES: Readonly<
  Record<HubConnectionState, Pick<ScreenStatus, 'tone'> & { key: MessageKey }>
> = {
  connected: { tone: 'live', key: 'connection.connected' },
  connecting: { tone: 'attention', key: 'connection.connecting_short' },
  unreachable: { tone: 'inactive', key: 'connection.unreachable' },
  unauthorized: { tone: 'attention', key: 'connection.signed_out' },
};

/**
 * The Hub's name and connection under every screen title (docs/UI_DESIGN.md 6.2, UI_INVENTORY
 * 2.1.05), a link to the Hubs page, where another Hub is picked.
 */
export function hubStatus(connection: HubConnectionState, name: string): ScreenStatus {
  const state = STATES[connection];
  return { label: t(state.key, { name }), tone: state.tone, href: '#/settings/hubs' };
}
