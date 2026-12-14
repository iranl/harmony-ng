import { formatNumber, t } from '../../../lib/i18n/index.svelte';

/** A size the Hub gives in KB, in MB with one decimal: `4.5 MB`. */
export function formatMegabytes(kb: number): string {
  return t('system.megabytes', {
    value: formatNumber(kb / 1024, { maximumFractionDigits: 1, minimumFractionDigits: 1 }),
  });
}

/** An uptime in its two largest units: `4 d 3 h`, `3 h 12 min`, `12 min`. */
export function formatUptime(seconds: number): string {
  const days = Math.floor(seconds / 86_400);
  const hours = Math.floor((seconds % 86_400) / 3_600);
  const minutes = Math.floor((seconds % 3_600) / 60);
  if (days > 0) return t('system.uptime_days', { days, hours });
  if (hours > 0) return t('system.uptime_hours', { hours, minutes });
  return t('system.uptime_minutes', { minutes });
}

/** The seconds in the Hub's own uptime text, `1d 4h 12m (101520s)`; null without them. */
export function uptimeSeconds(uptime: string): number | null {
  const seconds = /\((\d+)s\)/.exec(uptime)?.[1];
  return seconds === undefined ? null : Number(seconds);
}
