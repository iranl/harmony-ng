import { t } from '../../lib/i18n/index.svelte';
import type { ActivityFix, ActivityHelpDevice } from '../../lib/services/activities';
import { HubError } from '../../lib/services/http';
import { errorMessage } from '../../lib/util/errors';

/** One fix of the Fix it sheet, with what the device's state says of it. */
export interface DeviceFix {
  readonly fix: ActivityFix;
  readonly label: string;
  readonly hint: string;
  /** Null when the state cannot tell: no problem is known, so none is shown. */
  readonly needed: boolean | null;
}

/** The hint of a fix: `yes` when it is needed, `no` when the state already matches. */
function hint(needed: boolean | null, yes: string, no: string): string {
  if (needed === null) return t('devices.state_unknown');
  return needed ? yes : no;
}

/**
 * The fixes that apply to a device (docs/API.md 4.11): none for its power when it is always on or
 * has no power command, none for its input when the activity selects none.
 */
export function deviceFixes({ power, input }: ActivityHelpDevice): DeviceFix[] {
  const fixes: DeviceFix[] = [];
  if (power.kind !== 'always_on' && power.kind !== 'none') {
    fixes.push({
      fix: 'power',
      label: t('fix_it.off'),
      hint: hint(power.needed, t('devices.state_off'), t('fix_it.already_on')),
      needed: power.needed,
    });
  }
  if (input) {
    fixes.push({
      fix: 'input',
      label: t('fix_it.switch_input', { input: input.expected }),
      hint: hint(
        input.needed,
        t('fix_it.now_on', { input: input.observed ?? '' }),
        t('fix_it.already_selected'),
      ),
      needed: input.needed,
    });
  }
  return fixes;
}

/** Why the Hub refused, in the user's language for its two `409`s of docs/API.md 4.11. */
export function fixError(error: unknown): string {
  const reason = errorMessage(error);
  if (error instanceof HubError && error.status === 409) {
    if (/busy/i.test(reason)) return t('fix_it.busy');
    if (/not running/i.test(reason)) return t('fix_it.not_running');
  }
  return t('fix_it.failed', { error: reason });
}
