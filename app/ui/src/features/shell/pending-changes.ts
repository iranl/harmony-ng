import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import type { RfPendingChange, RfStatus } from '../../lib/services/types';

/** The changes the banner names; the others are counted there and listed under its details. */
const SHOWN = 3;
/** A remote with more changed settings than this has them named under the details only. */
const SHOWN_SETTINGS = 2;

/** The settings the Hub names (docs/API.md 7.4) and their labels on the remote's page. */
const SETTINGS: Partial<Record<string, MessageKey>> = {
  language: 'remote_settings.language',
  confirmActivity: 'remote_settings.confirm_activity',
  numpadEnabled: 'remote_settings.numpad',
  noScreen: 'remote_settings.headless',
  brightness: 'remote_settings.brightness',
  timeout: 'remote_settings.timeout',
  btnBacklight: 'remote_settings.backlight',
  nightStart: 'remote_settings.night_start',
  nightEnd: 'remote_settings.night_end',
  theme: 'remote_settings.theme',
  layout: 'remote_settings.layout',
  fontSize: 'remote_settings.font_size',
  touchEnabled: 'remote_settings.touchscreen',
  capButtonsEnabled: 'remote_settings.cap_buttons',
  touchSensitivity: 'remote_settings.sensitivity',
  gyroEnabled: 'remote_settings.gyro',
  powerDebug: 'remote_settings.debug',
  keyAckEnabled: 'remotes.key_ack_label',
};

/** What can happen to a device or an activity: the ends of their texts' keys. */
const ACTIONS = ['added', 'changed', 'removed'] as const;

/** The change in words, with every setting that has a label when `full`; '' for an unknown kind or
 *  action, and for a device or an activity without a name and an id. */
function changeText(change: RfPendingChange, full: boolean) {
  const { kind, slot, fields = [] } = change;
  switch (kind) {
    case 'device':
    case 'ha_device':
    case 'activity': {
      const action = ACTIONS.find((known) => known === change.action);
      const name = change.name || change.id;
      if (!action || !name) return '';
      const thing = kind === 'activity' ? 'activity' : 'device';
      return t(`rf.pending_${thing}_${action}`, { name });
    }
    case 'remote_buttons':
    case 'remote_settings': {
      const labels = fields.flatMap((field) => SETTINGS[field] ?? []);
      const named = labels.length > 0 && (full || fields.length <= SHOWN_SETTINGS);
      if (labels.length < fields.length) labels.push('rf.pending_other_settings');
      const what = kind === 'remote_buttons' ? 'screen.remote_buttons' : 'screen.remote_settings';
      return `${named ? labels.map((key) => t(key)).join(', ') : t(what)} (${t('rf.slot', { slot: slot ?? 0 })})`;
    }
    default:
      return '';
  }
}

export interface PendingChanges {
  /** The first changes and how many more there are, for the banner. */
  summary: string;
  /** Every change in full; empty when the summary already says it all. */
  all: string[];
}

/** What a push will send, or null when the Hub does not list it: the banner then stays general. */
export function pendingChanges(status: RfStatus | null): PendingChanges | null {
  const listed = status?.sync_pending_changes ?? [];
  const known = listed.filter((change) => changeText(change, false));
  if (!known.length) return null;
  const more = (count: number) => (count > 0 ? [t('rf.pending_more', { count })] : []);
  const total = listed.length + (status?.sync_pending_changes_omitted ?? 0);
  const texts = (changes: RfPendingChange[], full: boolean) => [
    ...changes.map((change) => changeText(change, full)),
    ...more(total - changes.length),
  ];
  const shown = texts(known.slice(0, SHOWN), false);
  const all = texts(known, true);
  return {
    summary: shown.join(' · '),
    all: total === known.length && all.join() === shown.join() ? [] : all,
  };
}
