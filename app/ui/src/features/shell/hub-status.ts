import type { ScreenStatus } from '../../lib/components/screen-status';
import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import type { HubConnectionState } from '../../lib/services/hub.svelte';

type ShownState = Pick<ScreenStatus, 'tone'> & { key: MessageKey };

const STATES: Readonly<Partial<Record<HubConnectionState, ShownState>>> = {
  connected: { tone: 'live', key: 'connection.connected' },
  connecting: { tone: 'attention', key: 'connection.connecting_short' },
  unreachable: { tone: 'inactive', key: 'connection.unreachable' },
};

/**
 * The Hub's name and connection under the title of the top-level screens (docs/UI_DESIGN.md 6.2,
 * UI_INVENTORY 2.1.05), a link to the Hubs page, where another Hub is picked. Connecting shows
 * after the grace period only, as the banner does: before it, the name alone with a neutral dot.
 * Signed out has no word: the shell then shows the sign-in card, whose subtitle says it.
 */
export function hubStatus(
  connection: HubConnectionState,
  connectingVisible: boolean,
  name: string,
): ScreenStatus {
  const href = '#/settings/hubs';
  const state = connection === 'connecting' && !connectingVisible ? undefined : STATES[connection];
  return state
    ? { label: t(state.key, { name }), tone: state.tone, href }
    : { label: name, tone: 'inactive', href };
}
