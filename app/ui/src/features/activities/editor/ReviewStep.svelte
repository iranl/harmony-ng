<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import type { Device } from '../../../lib/services/types';
  import {
    deviceInput,
    draftDevices,
    inputCommands,
    type ActivityDraft,
    type DraftProblem,
    type ProblemCode,
  } from '../draft';
  import { activityIconName } from '../icons';
  import type { ActivityButtons } from './activity-buttons.svelte';
  import { sequenceTexts } from './steps';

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
    onopen: (step: 'name' | 'devices' | 'inputs' | 'buttons' | 'sequences') => void;
  }

  let { draft, devices, problems, powerOff, buttons, onopen }: Props = $props();

  const problemKeys: Record<ProblemCode, MessageKey> = {
    name_missing: 'activity_editor.problem_name_missing',
    device_missing: 'activity_editor.problem_device_missing',
    step_device_missing: 'activity_editor.problem_step_device_missing',
    step_command_missing: 'activity_editor.problem_step_command_missing',
    step_command_unknown: 'activity_editor.problem_step_command_unknown',
    step_device_outside: 'activity_editor.problem_step_device_outside',
    input_twice: 'activity_editor.problem_input_twice',
    switched_twice: 'activity_editor.problem_switched_twice',
  };

  const chosen = $derived(draftDevices(draft, devices));
  const inputs = $derived(
    chosen
      .filter((device) => inputCommands(device).length > 0)
      .map(
        (device) =>
          `${device.name}: ${deviceInput(draft, device) ?? t('activity_editor.no_input')}`,
      ),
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

  function describe(problem: DraftProblem): string {
    return t(problemKeys[problem.code], {
      sequence: t(sequenceTexts(powerOff)[problem.sequence ?? 'start'].label),
      step: problem.step ?? '',
      device: problem.device ?? '',
      command: problem.command ?? '',
    });
  }
</script>

<div class="review-step">
  {#each problems as problem, index (index)}
    <Banner tone={problem.level === 'error' ? 'error' : 'warning'} message={describe(problem)} />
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
      title={t(powerOff ? 'activity_editor.power_off_steps' : 'activity_editor.advanced')}
      subtitle={powerOff ? stepCount : `${t('activity_editor.sequences')} · ${stepCount}`}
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
