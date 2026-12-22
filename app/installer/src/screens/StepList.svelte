<script lang="ts">
  import checkCircle from '@phosphor-icons/core/assets/regular/check-circle.svg?raw';
  import circleNotch from '@phosphor-icons/core/assets/regular/circle-notch.svg?raw';
  import circle from '@phosphor-icons/core/assets/regular/circle.svg?raw';
  import skipForwardCircle from '@phosphor-icons/core/assets/regular/skip-forward-circle.svg?raw';
  import xCircle from '@phosphor-icons/core/assets/regular/x-circle.svg?raw';
  import Icon from '@ui/lib/components/Icon.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import { phosphorPaths } from '@ui/lib/icons/phosphor';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Device } from '../lib/backend';
  import type { StepState, StepView } from '../lib/install.svelte';
  import { messageText, stepLabel } from '../lib/messages';
  import { measureDetail, measureValue } from '../lib/progress';

  interface Props {
    steps: readonly StepView[];
    device: Device;
    /** When the installer's counts arrived, in milliseconds: the rate and the stall are read against it. */
    clock?: () => number;
  }

  let { steps, device, clock = Date.now }: Props = $props();

  // A transfer's rate, time left and stall move with time, not only with the installer's counts.
  let now = $state(Date.now());
  const counting = $derived(steps.some((step) => step.measure?.kind === 'transfer'));
  $effect(() => {
    if (!counting) return;
    now = clock();
    const timer = setInterval(() => (now = clock()), 1000);
    return () => clearInterval(timer);
  });

  const ICONS: Record<StepState, readonly string[]> = {
    waiting: phosphorPaths(circle),
    running: phosphorPaths(circleNotch),
    done: phosphorPaths(checkCircle),
    skipped: phosphorPaths(skipForwardCircle),
    failed: phosphorPaths(xCircle),
  };

  function statusText(step: StepView): string {
    const measured = step.measure && measureValue(step.measure);
    if (step.state === 'running' && measured) return measured;
    if (step.state === 'running' && step.percent !== null) {
      return ti('status.percent', { percent: step.percent });
    }
    return ti(`status.${step.state}` as const);
  }

  /** The step's message, then what its transfer has moved, at what rate, and the time left. */
  function subtitle(step: StepView): string | undefined {
    const message = step.text ? messageText(step.text) : '';
    const detail = step.measure ? measureDetail(step.measure, now) : '';
    return [message, detail].filter(Boolean).join(' · ') || undefined;
  }
</script>

<ListGroup label={ti('steps.label')}>
  {#each steps as step (step.id)}
    <ListRow title={stepLabel(step.id, device)} subtitle={subtitle(step)} value={statusText(step)}>
      {#snippet leading()}
        <span class="state {step.state}"><Icon paths={ICONS[step.state]} /></span>
      {/snippet}
    </ListRow>
  {/each}
</ListGroup>

<style>
  .state {
    display: inline-flex;
    color: var(--text-variant);
  }

  .running {
    color: var(--primary);
  }

  .done {
    color: var(--live);
  }

  .failed {
    color: var(--error);
  }

  @media (prefers-reduced-motion: no-preference) {
    .running {
      animation: spin 1.2s linear infinite;
    }
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }
</style>
