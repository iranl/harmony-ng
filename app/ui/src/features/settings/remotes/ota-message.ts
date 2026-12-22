import { formatNumber, t } from '../../../lib/i18n/index.svelte';
import type { OtaView } from '../../../lib/services/rf-status';

/** The RF update under way in the user's words, for the slot card and the Updates screen. */
export function otaMessage(ota: OtaView): string {
  switch (ota.phase) {
    case 'preparing':
      return t('rf.ota_preparing');
    case 'sending':
      return t('rf.ota_sending', {
        percent: ota.percent,
        sent: formatNumber(ota.sentKb),
        total: formatNumber(ota.totalKb),
      });
    case 'installing':
      return t('rf.ota_installing');
    case 'failed':
      return t('rf.ota_failed', { error: ota.error });
    default:
      return '';
  }
}
