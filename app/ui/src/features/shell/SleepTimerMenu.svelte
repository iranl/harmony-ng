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
    /** A small button, an icon alone while no timer runs: a running one says the time left. */
    compact?: boolean;
  }

  let { control, compact = false }: Props = $props();

  const timerPaths = phosphorPaths(timerIcon);
  const timer = $derived(control.hub.sleepTimer?.active ? control.hub.sleepTimer : null);

  const iconOnly = $derived(compact && timer === null);

  // remainingS is the time left when the Hub sent it: count down from when it arrived.
  let receivedAt = $state(Date.now());
  let now = $state(Date.now());
  $effect(() => {
    void control.hub.sleepTimer;
    receivedAt = now = Date.now();
  });
  $effect(() => {
    if (!timer) return;
    const tick = setInterval(() => (now = Date.now()), TICK_MS);
    return () => clearInterval(tick);
  });

  const label = $derived(
    timer?.remainingS != null
      ? t('activity.sleep_left', {
          count: sleepTimerMinutesLeft(timer.remainingS, now - receivedAt),
        })
      : t('activity.sleep_timer'),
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

<!-- The time left is the trigger's text, so the button's name says the timer's state. -->
<div class="sleep-timer" class:active={timer !== null}>
  <Menu
    label={t('activity.sleep_timer')}
    {items}
    size={compact ? 'small' : undefined}
    title={iconOnly ? t('activity.sleep_timer') : undefined}
    trigger={iconOnly ? icon : iconAndText}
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
</style>
