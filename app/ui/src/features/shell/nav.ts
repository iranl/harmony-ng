import type { MessageKey } from '../../lib/i18n/index.svelte';
import type { TabId } from '../../lib/router/routes';

export interface NavigationTab {
  readonly id: TabId;
  readonly labelKey: MessageKey;
  readonly href: string;
}

/** The four destinations, in bottom bar and rail order. */
export const tabs: readonly NavigationTab[] = [
  { id: 'remote', labelKey: 'nav.remote', href: '#/remote' },
  { id: 'activities', labelKey: 'nav.activities', href: '#/activities' },
  { id: 'devices', labelKey: 'nav.devices', href: '#/devices' },
  { id: 'settings', labelKey: 'nav.settings', href: '#/settings' },
];
