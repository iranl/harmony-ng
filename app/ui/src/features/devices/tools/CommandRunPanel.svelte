<script lang="ts">
  import { onDestroy } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Device, DeviceCommand } from '../../../lib/services/types';
  import { DEFAULT_GAP_MS, MAX_GAP_MS, type CommandRun } from './command-run.svelte';

  /**
   * The gap, Start and Stop, and the stepped meter of a run of commands (docs/UI_DESIGN.md 8,
   * Progress), shared by the IR lab and Send all. Leaving the panel stops the run: nothing keeps
   * sending to a device nobody is watching.
   */
  interface Props {
    run: Pick<
      CommandRun,
      'running' | 'done' | 'total' | 'current' | 'failures' | 'stopped' | 'start' | 'stop'
    >;
    device: Device;
    commands: readonly DeviceCommand[];
    /** The Hub is out of reach: no run can start. */
    disabled?: boolean;
  }

  let { run, device, commands, disabled = false }: Props = $props();

  let gap = $state(DEFAULT_GAP_MS);
  const started = $derived(run.running || run.total > 0);

  const status = $derived.by(() => {
    const counts = { done: run.done, total: run.total };
    if (run.running) return t('ir_tools.sending', { command: run.current ?? '', ...counts });
    if (run.stopped) return t('ir_tools.stopped', counts);
    return t('ir_tools.finished', { count: run.total });
  });

  onDestroy(() => run.stop());
</script>

<div class="panel">
  <Stepper
    label={t('ir_tools.gap')}
    decrementLabel={t('ir_tools.gap_less')}
    incrementLabel={t('ir_tools.gap_more')}
    hint={t('ir_tools.gap_hint')}
    min={0}
    max={MAX_GAP_MS}
    step={100}
    disabled={run.running}
    bind:value={gap}
  />

  <div class="actions">
    {#if run.running}
      <Button variant="outlined" onclick={() => run.stop()}>{t('ir_tools.stop')}</Button>
    {:else}
      <Button
        disabled={disabled || commands.length === 0}
        onclick={() => void run.start(device, commands, gap)}
      >
        {t('ir_tools.start', { count: commands.length })}
      </Button>
    {/if}
  </div>

  {#if started}
    <Progress variant="stepped" label={t('ir_tools.progress')} value={run.done} max={run.total} />
  {/if}
  <p class="status" role="status">{started ? status : ''}</p>

  {#if run.failures.length > 0}
    <p class="failed">{t('ir_tools.failed_count', { count: run.failures.length })}</p>
    <ul class="failures">
      {#each run.failures as failure, index (index)}
        <li>{t('ir_tools.failure', { command: failure.command, error: failure.error })}</li>
      {/each}
    </ul>
  {/if}
</div>

<style>
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .actions {
    display: flex;
    gap: var(--space-2);
  }

  .status {
    min-height: 1.4em;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }

  .failed {
    margin: 0;
    color: var(--error);
    font-size: var(--size-label);
  }

  .failures {
    margin: 0;
    padding-inline-start: var(--space-5);
    font-size: var(--size-label);
  }
</style>
