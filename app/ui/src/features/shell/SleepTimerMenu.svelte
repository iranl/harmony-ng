<script lang="ts">
  import timerIcon from '@phosphor-icons/core/assets/regular/timer.svg?raw';
  import Icon from '../../lib/components/Icon.svelte';
  import Menu, { type MenuItem } from '../../lib/components/Menu.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { SLEEP_TIMER_MINUTES, sleepTimerMinutesLeft } from '../../lib/services/activities';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';

  /** How often the time left is drawn again between two events of the Hub. */
  const TICK_MS = 30_000;
  const CANCEL = 'cancel';

  interface Props {
    control: Pick<ActivityControl, 'hub' | 'setSleepTimer'>;
    /**
     * `small`: an icon alone while no timer runs, then the time left beside it. `round`: always
     * an icon, for a header or a bar short of room, with the minutes left under it.
     */
    look?: 'small' | 'round';
  }

  let { control, look }: Props = $props();

  const timerPaths = phosphorPaths(timerIcon);
  const timer = $derived(control.hub.sleepTimer?.active ? control.hub.sleepTimer : null);

  // remainingS is the time left when the Hub sent it: count down from when it arrived, which can
  // be before this menu was shown.
  let now = $state(Date.now());
  $effect(() => {
    void control.hub.sleepTimer;
    now = Date.now();
  });
  $effect(() => {
    if (!timer) return;
    const tick = setInterval(() => (now = Date.now()), TICK_MS);
    return () => clearInterval(tick);
  });

  const left = $derived(
    timer?.remainingS != null
      ? sleepTimerMinutesLeft(timer.remainingS, Math.max(0, now - control.hub.sleepTimerAt))
      : undefined,
  );
  const label = $derived(
    left === undefined ? t('activity.sleep_timer') : t('activity.sleep_left', { count: left }),
  );

  const items = $derived<MenuItem[]>([
    ...(timer ? [{ id: CANCEL, label: t('activity.sleep_cancel') }] : []),
    ...SLEEP_TIMER_MINUTES.map((minutes) => ({
      id: String(minutes),
      label:
        minutes % 60 === 0
          ? t('activity.sleep_hours', { count: minutes / 60 })
          : t('activity.sleep_minutes', { count: minutes }),
    })),
  ]);
</script>

<!-- The time left is the trigger's text, or its label when round: the name says the state. -->
<div
  class="sleep-timer {look}"
  class:active={timer !== null}
  style:--minutes-left={left === undefined ? 'none' : `'${left}′'`}
>
  <Menu
    label={look === 'round' ? label : t('activity.sleep_timer')}
    {items}
    size={look === 'small' ? look : undefined}
    trigger={look === 'round' || (look && timer === null) ? icon : iconAndText}
    onselect={(id) => void control.setSleepTimer(id === CANCEL ? 0 : Number(id))}
  />
</div>

{#snippet icon()}<Icon paths={timerPaths} size={20} />{/snippet}
{#snippet iconAndText()}
  {@render icon()}
  <span>{label}</span>
{/snippet}

<style>
  .sleep-timer :global(svg) {
    flex: 0 0 auto;
  }

  .sleep-timer.active :global(button[aria-haspopup]) {
    color: var(--primary);
  }

  .round :global(button[aria-haspopup]) {
    flex-direction: column;
    gap: 0;
    width: var(--touch-min);
    min-width: var(--touch-min);
    padding: 0;
    background: var(--key);
    color: var(--text);
  }

  .round :global(button[aria-haspopup])::after {
    content: var(--minutes-left);
    font-size: var(--size-overline);
  }
</style>
