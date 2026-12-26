<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Device } from '../../../lib/services/types';
  import {
    deviceInput,
    draftDevices,
    inputCommands,
    inputInCondition,
    type ActivityDraft,
    type DraftProblem,
  } from '../draft';
  import { activityIconName } from '../icons';
  import type { ActivityButtons } from './activity-buttons.svelte';
  import { problemText } from './problems';
  import type { StepId } from './steps';

  /**
   * What will be saved, each part a way back to its step, and what the checks found before the
   * save (docs/UI_INVENTORY.md 6.15).
   */
  interface Props {
    draft: ActivityDraft;
    devices: Device[];
    problems: DraftProblem[];
    powerOff: boolean;
    /** The Buttons step's choice, of the draft's devices. */
    buttons: Pick<ActivityButtons, 'summary'>;
    onopen: (step: StepId) => void;
  }

  let { draft, devices, problems, powerOff, buttons, onopen }: Props = $props();

  const chosen = $derived(draftDevices(draft, devices));
  const inputOf = (device: Device) =>
    deviceInput(draft, device) ??
    t(
      inputInCondition(draft, device)
        ? 'activity_editor.input_in_condition'
        : 'activity_editor.no_input',
    );
  const inputs = $derived(
    chosen
      .filter((device) => inputCommands(device).length > 0)
      .map((device) => `${device.name}: ${inputOf(device)}`),
  );

  const stepCount = $derived(
    powerOff
      ? t('activities.steps_power_off', {
          off: draft.startSequence.length,
          leave: draft.stopSequence.length,
        })
      : t('activities.steps', {
          start: draft.startSequence.length,
          stop: draft.stopSequence.length,
        }),
  );
</script>

<div class="review-step">
  {#each problems as problem, index (index)}
    <Banner
      tone={problem.level === 'error' ? 'error' : 'warning'}
      message={problemText(problem, powerOff)}
    />
  {/each}

  <SectionLabel id="review-label" label={t('activity_editor.summary')} level={3} />
  <ListGroup labelledby="review-label">
    {#if !powerOff}
      <ListRow
        title={draft.name.trim() || t('activity_editor.name_required')}
        subtitle={t('activity_editor.summary_name', {
          icon: activityIconName(draft.icon),
          order: draft.order,
        })}
        chevron
        onclick={() => onopen('name')}
      />
      <ListRow
        title={t('activity_editor.devices_count', { count: chosen.length })}
        subtitle={chosen.map((device) => device.name).join(', ') || undefined}
        chevron
        onclick={() => onopen('devices')}
      />
      <ListRow
        title={t('activity_editor.inputs')}
        subtitle={inputs.join(' · ') || t('activity_editor.no_inputs_at_all')}
        chevron
        onclick={() => onopen('inputs')}
      />
      <ListRow
        title={t('activity_editor.step_buttons')}
        subtitle={buttons.summary(draftDevices(draft, devices))}
        chevron
        onclick={() => onopen('buttons')}
      />
    {/if}
    <ListRow
      title={t(powerOff ? 'activity_editor.power_off_steps' : 'activity_editor.step_sequences')}
      subtitle={stepCount}
      chevron
      onclick={() => onopen('sequences')}
    />
  </ListGroup>
</div>

<style>
  .review-step {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }
</style>
