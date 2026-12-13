<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { POWER_OFF_ID } from '../../lib/services/activities';
  import type {
    ActivityControl,
    TransitionFailure,
  } from '../../lib/services/activity-control.svelte';
  import { failureMessage, stepFailureLabel } from './transition';

  interface Props {
    control: ActivityControl;
    failure: TransitionFailure;
    /** Sending the sequence again and editing the activity are for admins (docs/API.md 11.5). */
    canRepair: boolean;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let { control, failure, canRepair, snackbar = appSnackbar() }: Props = $props();

  // Today's Hub sends every step even when one fails: Retry sends the start sequence again, Fix
  // opens the activity (an unknown device or command is a configuration error), Stop turns off.
  async function retry(): Promise<void> {
    const toggles = await control.resend();
    if (toggles === null) return;
    snackbar.show(
      toggles.length === 0
        ? t('activity.resent')
        : t('activity.resent_toggles', {
            devices: toggles.map((device) => device.name).join(', '),
          }),
    );
  }
</script>

<div class="failure-card">
  <p class="title" role="alert">{failureMessage(control, failure)}</p>
  {#each failure.steps as step (step.step)}
    <p class="detail">{step.desc} · {stepFailureLabel(step.failure)}</p>
  {/each}
  <div class="actions">
    {#if canRepair && failure.target !== POWER_OFF_ID}
      <Button variant="tonal" size="small" onclick={() => void retry()}>
        {t('actions.retry')}
      </Button>
    {/if}
    {#if canRepair && failure.activity !== null}
      <Button
        variant="text"
        size="small"
        href="#/activities/{encodeURIComponent(failure.activity)}/edit"
      >
        {t('activity.fix')}
      </Button>
    {/if}
    {#if failure.target !== POWER_OFF_ID}
      <Button variant="text" size="small" onclick={() => void control.powerOff()}>
        {t('activity.stop')}
      </Button>
    {/if}
    <Button variant="text" size="small" onclick={() => control.dismissFailure()}>
      {t('actions.close')}
    </Button>
  </div>
</div>

<style>
  .failure-card {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    padding: var(--space-4);
    border-inline-start: 4px solid var(--error);
    border-radius: var(--radius-card);
    background: var(--card);
    color: var(--text);
    font-family: var(--font-sans);
  }

  .title,
  .detail {
    margin: 0;
  }

  .title {
    font-size: var(--size-row);
    font-weight: 500;
  }

  .detail {
    color: var(--text-variant);
    font-size: var(--size-label);
    overflow-wrap: anywhere;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
    margin-top: var(--space-2);
  }
</style>
