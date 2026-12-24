<script lang="ts">
  import checkIcon from '@phosphor-icons/core/assets/regular/check-circle.svg?raw';
  import warningIcon from '@phosphor-icons/core/assets/regular/warning-circle.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import Progress from '../../lib/components/Progress.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import { nextLabel, stepFailureLabel, transitionTitle } from './transition';

  interface Props {
    control: ActivityControl;
    /** The Remote tab lists every step, under its own heading that names the transition. */
    detailed?: boolean;
  }

  let { control, detailed = false }: Props = $props();

  const icons = { sent: phosphorPaths(checkIcon), failed: phosphorPaths(warningIcon) };
  const title = $derived(transitionTitle(control));
  const lastStep = $derived(control.steps.at(-1));
  const counted = $derived(lastStep !== undefined && lastStep.total > 0);
  // The Remote tab shows the steps themselves below.
  const detail = $derived.by(() => {
    if (!lastStep || !counted) return t('remote.waiting');
    const count = t('activity.step', { step: lastStep.step, total: lastStep.total });
    return detailed ? count : `${count} · ${lastStep.desc}`;
  });
</script>

<div class="transition-card">
  <!-- Not a live region: ActivityAnnouncer says the start and the end, not each step. -->
  <div class="text">
    {#if !detailed}<p class="title">{title}</p>{/if}
    <p class="detail">{detail}</p>
    {#if control.queued !== null}
      <p class="detail">{nextLabel(control, control.queued)}</p>
    {/if}
  </div>
  <!-- Only a start can be cancelled: the Hub then goes back to the activity before it. -->
  {#if control.phase === 'starting'}
    <Button variant="text" size="small" onclick={() => void control.cancel()}>
      {t('actions.cancel')}
    </Button>
  {/if}
  <div class="meter">
    {#if lastStep && counted}
      <Progress variant="stepped" value={lastStep.step} max={lastStep.total} label={title} />
    {:else}
      <Progress label={title} />
    {/if}
  </div>
  {#if detailed && control.steps.length > 0}
    <ol class="steps" aria-label={t('remote.steps')}>
      {#each control.steps as step (step.step)}
        <li class="step" class:failed={step.failure !== undefined}>
          <Icon paths={step.failure ? icons.failed : icons.sent} size={20} />
          <span class="step-text">{step.desc}</span>
          <span class="step-state">
            {step.failure ? stepFailureLabel(step.failure) : t('remote.step_sent')}
          </span>
        </li>
      {/each}
    </ol>
  {/if}
</div>

<style>
  .transition-card {
    display: grid;
    grid-template-columns: 1fr auto;
    align-items: start;
    gap: var(--space-2) var(--space-3);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
    color: var(--text);
    font-family: var(--font-sans);
  }

  .text {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    min-width: 0;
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

  .meter,
  .steps {
    grid-column: 1 / -1;
  }

  .steps {
    margin: var(--space-2) 0 0;
    padding: 0;
    list-style: none;
  }

  .step {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: var(--row-min);
    color: var(--live);
  }

  .step + .step {
    border-top: 1px solid var(--divider);
  }

  .step.failed,
  .step.failed .step-state {
    color: var(--error);
  }

  .step-text {
    flex: 1 1 auto;
    min-width: 0;
    color: var(--text);
    font-size: var(--size-row);
    overflow-wrap: anywhere;
  }

  .step-state {
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
