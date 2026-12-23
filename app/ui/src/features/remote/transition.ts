import { t } from '../../lib/i18n/index.svelte';
import { POWER_OFF_ID, type HelpToggleDevice } from '../../lib/services/activities';
import type {
  ActivityControl,
  StepFailure,
  TransitionFailure,
} from '../../lib/services/activity-control.svelte';

type TransitionView = Pick<ActivityControl, 'target' | 'activityById'>;

/** An activity's name; the id when the list does not have it (deleted, or not read yet). */
export function activityName(control: Pick<ActivityControl, 'activityById'>, id: string): string {
  return control.activityById(id)?.name ?? id;
}

/** "Starting Watch TV…", "Turning off…", or "Switching activity…" while the target is unknown. */
export function transitionTitle(control: TransitionView): string {
  const target = control.target;
  if (target === POWER_OFF_ID) return t('activity.stopping');
  if (target === null) return t('activity.switching');
  return t('activity.starting', { name: activityName(control, target) });
}

/** "Next: Listen to Music", for the request the Hub holds until the transition ends. */
export function nextLabel(control: Pick<ActivityControl, 'activityById'>, id: string): string {
  return id === POWER_OFF_ID
    ? t('activity.next_off')
    : t('activity.next', { name: activityName(control, id) });
}

/** What a sequence sent again left out: the power keys that are toggles. */
export function resentMessage(toggles: readonly HelpToggleDevice[]): string {
  return toggles.length === 0
    ? t('activity.resent')
    : t('activity.resent_toggles', { devices: toggles.map((device) => device.name).join(', ') });
}

export function stepFailureLabel(failure: StepFailure): string {
  const keys = {
    device: 'activity.unknown_device',
    command: 'activity.unknown_command',
    send: 'activity.not_sent',
  } as const;
  return t(keys[failure]);
}

export function failureMessage(
  control: Pick<ActivityControl, 'activityById'>,
  failure: TransitionFailure,
): string {
  return failure.target === POWER_OFF_ID
    ? t('activity.failed_stop', { count: failure.count })
    : t('activity.failed_start', {
        count: failure.count,
        name: activityName(control, failure.target),
      });
}
