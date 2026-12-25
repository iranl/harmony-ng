<script lang="ts">
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import { untrack } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
  import ScrollStrip from '../../lib/components/ScrollStrip.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type {
    ActivityActionError,
    ActivityControl,
  } from '../../lib/services/activity-control.svelte';
  import FailureCard from '../remote/FailureCard.svelte';
  import { activityName } from '../remote/transition';
  import TransitionCard from '../remote/TransitionCard.svelte';
  import SleepTimerMenu from './SleepTimerMenu.svelte';

  interface Props {
    control: ActivityControl;
    /** Sending the sequence again and editing the activity are for admins (docs/API.md 11.5). */
    canRepair: boolean;
    /** The transition and its failure; the Remote tab shows them itself, with every step. */
    details?: boolean;
    /** As wide as a wide page (docs/UI_DESIGN.md 6.1). */
    wide?: boolean;
    /** A running timer as an icon with its minutes, which leaves the activities their room. */
    shortTimer?: boolean;
    /** Leaves out the activities, the sleep timer and Power Off: only a transition shows. */
    hideSwitcher?: boolean;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    control,
    canRepair,
    details = true,
    wide = false,
    shortTimer = false,
    hideSwitcher = false,
    snackbar = appSnackbar(),
  }: Props = $props();

  const powerPaths = phosphorPaths(powerIcon);
  const connected = $derived(control.phase !== 'unknown');
  const off = $derived(control.phase === 'off');
  const timerRuns = $derived(control.hub.sleepTimer?.active === true);
  // Nothing to switch to and nothing to turn off: the bar would only hold a disabled button.
  const shown = $derived(
    control.activities !== null &&
      (control.activities.length > 0 || control.phase === 'running' || control.transitioning),
  );

  function errorText(error: ActivityActionError): string {
    switch (error.action) {
      case 'start':
        return t('activity.start_failed', {
          name: activityName(control, error.activity ?? ''),
          error: error.message,
        });
      case 'power_off':
        return t('activity.power_off_failed', { error: error.message });
      case 'cancel':
        return t('activity.cancel_failed', { error: error.message });
      case 'resend':
        return t('activity.resend_failed', { error: error.message });
      case 'restart':
        return t('activity.restart_failed', { error: error.message });
      case 'sleep_timer':
        return t('activity.sleep_failed', { error: error.message });
    }
  }

  // A failed start or power off can be sent again from the snackbar.
  function retryOf(error: ActivityActionError): (() => void) | undefined {
    if (error.action === 'start' && error.activity) {
      const id = error.activity;
      return () => void control.startActivity(id);
    }
    if (error.action === 'power_off') return () => void control.powerOff();
    return undefined;
  }

  // The banner is over every view: the one place that reports the requests every screen makes.
  // It takes each error as it shows it, so a banner mounted again (after a sign-in) does not
  // report it twice.
  $effect(() => {
    const error = control.error;
    if (!error) return;
    untrack(() => {
      control.error = null;
      const retry = retryOf(error);
      snackbar.show(errorText(error), {
        action: retry ? { label: t('actions.retry'), onclick: retry } : undefined,
      });
    });
  });
</script>

{#if shown && (!hideSwitcher || (details && (control.transitioning || control.failure)))}
  <section class="activity-banner" class:wide aria-label={t('activity.banner')}>
    {#if !hideSwitcher}
      <div class="bar">
        <ScrollStrip current={control.phase === 'running' ? control.currentId : null}>
          <ul class="switcher">
            {#each control.activities ?? [] as activity (activity.id)}
              {@const current = control.phase === 'running' && activity.id === control.currentId}
              <li>
                <Button
                  size="small"
                  variant={current ? 'tonal' : 'outlined'}
                  aria-pressed={current}
                  disabled={!connected}
                  onclick={() => {
                    if (!current) void control.startActivity(activity.id);
                  }}
                >
                  <ItemIcon icon={activity.icon} paths={activityIconPaths(activity)} size={20} />
                  <span>{activity.name}</span>
                </Button>
              </li>
            {/each}
          </ul>
        </ScrollStrip>
        <div class="actions">
          {#if control.phase === 'running' && control.sleepTimerSupported}
            <SleepTimerMenu {control} look={shortTimer && timerRuns ? 'round' : 'small'} />
          {/if}
          <Button
            size="small"
            variant="power"
            disabled={!connected || (off && !control.transitioning)}
            aria-label={t('activity.power_off')}
            title={t('activity.power_off')}
            onclick={() => void control.powerOff()}
          >
            <Icon paths={powerPaths} size={20} />
          </Button>
        </div>
      </div>
    {/if}
    {#if details && control.transitioning}
      <TransitionCard {control} />
    {:else if details && control.failure}
      <FailureCard {control} failure={control.failure} {canRepair} {snackbar} />
    {/if}
  </section>
{/if}

<style>
  .activity-banner {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    width: 100%;
    max-width: var(--page);
    margin-inline: auto;
    font-family: var(--font-sans);
  }

  .activity-banner.wide {
    max-width: var(--page-wide);
  }

  /* The actions stay clear of the activities: a missed click must not turn everything off. */
  .bar {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-6);
    /* The strip's own padding, so the first button starts at the page's edge. */
    margin-inline-start: calc(-1 * var(--space-1));
  }

  /* The padding is for the focus ring and the 48 px hit areas, which the strip would cut off. */
  .switcher {
    display: flex;
    gap: var(--space-2);
    margin: 0;
    padding: var(--space-1);
    list-style: none;
  }

  .switcher li {
    flex: none;
  }

  .actions {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-4);
  }

  /* The buttons that are an icon alone have a tooltip: round, 40 px, with a 48 px hit area. */
  .actions :global(.button[title]) {
    width: 40px;
    padding: 0;
  }
</style>
