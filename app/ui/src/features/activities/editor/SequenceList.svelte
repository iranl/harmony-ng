<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { ActivityStep, Device } from '../../../lib/services/types';
  import { moveItem } from '../../../lib/util/list';
  import { conditionStep } from '../conditions';
  import { commandStep, delayStep, stepKind, switchedStep } from '../sequence';
  import StepRow from './StepRow.svelte';

  /**
   * One sequence's steps, with the buttons that add a command, a delay, a condition or the
   * Switched point. A branch of an If step is such a list too (`branchOf`).
   */
  interface Props {
    /** Accessible name of the list. */
    label: string;
    steps: ActivityStep[];
    devices: Device[];
    /** Every device of the Hub, for the values of a Combined device's commands; `devices` if not given. */
    inventory?: readonly Device[];
    /** Offers the Switched point, which only activity sequences have. */
    switched?: boolean;
    /** The sequence turns devices off, which the state its steps wait for starts with. */
    turnsOff?: boolean;
    /** Offers when a step is done and what its failure does (capability `fsm`). */
    rules?: boolean;
    /** Offers If steps, and lets those there be edited (capability `step_conditions`). */
    conditions?: boolean;
    /**
     * The number of the If step whose branch this is: the Hub takes no Switched point and no power
     * command in it. Nor is another If step offered there; one that came with it can be edited.
     */
    branchOf?: string;
    /** The If step itself runs in the background. */
    background?: boolean;
  }

  let {
    label,
    steps = $bindable(),
    devices,
    inventory,
    switched = true,
    turnsOff = false,
    rules = false,
    conditions = false,
    branchOf,
    background = false,
  }: Props = $props();

  /** The place of the Switched point, -1 without one. */
  const switchedAt = $derived(steps.findIndex((step) => stepKind(step) === 'switched'));

  /**
   * Which rows have their rules unfolded, by place: kept here, as the rows are keyed by position.
   * Keyed by step they would move in the page, and the button just pressed would lose the focus.
   */
  let unfolded = $state<boolean[]>([]);

  /**
   * Changes the steps' order or number, and the unfolded lines with them; not those in the branches
   * of an If step, whose lists keep their own.
   */
  function rearrange(change: <T>(list: T[]) => T[]): void {
    unfolded = change(steps.map((_, i) => unfolded[i] ?? false));
    steps = change(steps);
  }

  function replace(index: number, step: ActivityStep): void {
    steps = steps.map((current, i) => (i === index ? step : current));
  }
</script>

{#if steps.length === 0}
  <p class="empty">{t('activity_editor.no_steps')}</p>
{:else}
  <ol class="steps" aria-label={label}>
    {#each steps as step, index (index)}
      <StepRow
        {step}
        position={index + 1}
        count={steps.length}
        {devices}
        {inventory}
        {switched}
        conditions={conditions || branchOf !== undefined}
        {branchOf}
        background={background || (switchedAt >= 0 && index > switchedAt)}
        {turnsOff}
        {rules}
        bind:unfolded={() => unfolded[index] ?? false, (open) => (unfolded[index] = open)}
        onchange={(next) => replace(index, next)}
        onmove={(delta) => rearrange((list) => moveItem(list, index, index + delta))}
        ondelete={() => rearrange((list) => list.filter((_, i) => i !== index))}
      />
    {/each}
  </ol>
{/if}

<div class="add">
  <Button
    variant="tonal"
    size="small"
    onclick={() => (steps = [...steps, commandStep(devices[0]?.id ?? '', '')])}
  >
    {t('activity_editor.add_command')}
  </Button>
  <Button variant="tonal" size="small" onclick={() => (steps = [...steps, delayStep()])}>
    {t('activity_editor.add_delay')}
  </Button>
  {#if conditions}
    <Button
      variant="tonal"
      size="small"
      onclick={() => (steps = [...steps, conditionStep(devices)])}
    >
      {t('activity_editor.add_condition')}
    </Button>
  {/if}
  {#if switched && branchOf === undefined && switchedAt < 0}
    <Button variant="tonal" size="small" onclick={() => (steps = [...steps, switchedStep()])}>
      {t('activity_editor.add_switched')}
    </Button>
  {/if}
</div>

<style>
  .steps {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    margin: 0;
    padding: 0;
  }

  .empty {
    margin: 0;
    color: var(--text-variant);
  }

  .add {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }
</style>
