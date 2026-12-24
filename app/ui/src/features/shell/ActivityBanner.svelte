<script lang="ts">
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import { untrack } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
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
    /**
     * The expanded window's bar: every activity in view, on as many lines as it takes, and beside
     * them the sleep timer and Power Off as icons.
     */
    wide?: boolean;
    /** Leaves out the activities, the sleep timer and Power Off: only a transition shows. */
    hideSwitcher?: boolean;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    control,
    canRepair,
    details = true,
    wide = false,
    hideSwitcher = false,
    snackbar = appSnackbar(),
  }: Props = $props();

  const powerPaths = phosphorPaths(powerIcon);
  const connected = $derived(control.phase !== 'unknown');
  const off = $derived(control.phase === 'off');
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
        <div class="actions">
          {#if control.phase === 'running' && control.sleepTimerSupported}
            <SleepTimerMenu {control} compact={wide} />
          {/if}
          <Button
            size="small"
            variant="power"
            disabled={!connected || (off && !control.transitioning)}
            aria-label={t('activity.power_off')}
            title={wide ? t('activity.power_off') : undefined}
            onclick={() => void control.powerOff()}
          >
            <Icon paths={powerPaths} size={20} />
            {#if !wide}<span>{t('activity.power_off')}</span>{/if}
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

  /* The actions go to a line of their own when they would leave the activities too little room. */
  .bar {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2) var(--space-3);
  }

  /* One row that scrolls sideways, whatever the number of activities, unless it wraps. */
  .switcher {
    display: flex;
    flex: 1 1 14rem;
    gap: var(--space-2);
    min-width: 0;
    margin: 0;
    padding: var(--space-1) 0;
    overflow-x: auto;
    list-style: none;
    scrollbar-width: none;
  }

  .switcher li {
    flex: 0 0 auto;
  }

  /*
   * Every activity in view, with the actions on their first line, clear of them: a missed click
   * must not turn everything off. The small buttons' 48 px hit areas reach 4 px past them, within
   * the 8 px row gap.
   */
  .wide .bar {
    flex-wrap: nowrap;
    align-items: flex-start;
    column-gap: var(--space-6);
  }

  .wide .switcher {
    flex-wrap: wrap;
    overflow-x: visible;
  }

  /* A name longer than the line wraps in its button, or it would run under the actions. */
  .wide .switcher li {
    flex-shrink: 1;
    min-width: 0;
  }

  .wide .switcher :global(.button) {
    line-height: 1.25;
    overflow-wrap: anywhere;
  }

  /* Sleep timer and Power Off: one under the other when a long language leaves no room. */
  .actions {
    display: flex;
    flex: 0 1 auto;
    flex-wrap: wrap;
    justify-content: flex-end;
    align-items: center;
    gap: var(--space-2);
    margin-inline-start: auto;
  }

  .wide .actions {
    flex: none;
    flex-wrap: nowrap;
    gap: var(--space-4);
    /* Level with the first line of the activities, which has the same. */
    padding-top: var(--space-1);
  }

  /* The buttons that are an icon alone have a tooltip: round, 40 px, with a 48 px hit area. */
  .wide .actions :global(.button[title]) {
    width: 40px;
    padding: 0;
  }
</style>
