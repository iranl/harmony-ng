<script lang="ts">
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Device } from '../../../lib/services/types';
  import {
    deviceInput,
    draftDevices,
    inputCommands,
    inputInCondition,
    withDeviceInput,
    type ActivityDraft,
  } from '../draft';

  /**
   * The input each device switches to when the activity starts: an input step of the turn-on
   * sequence. The editor announces the inputs it proposed, with an undo.
   */
  interface Props {
    draft: ActivityDraft;
    devices: Device[];
  }

  let { draft = $bindable(), devices }: Props = $props();

  const NONE = '';
  const chosen = $derived(draftDevices(draft, devices));
  const withInputs = $derived(chosen.filter((device) => inputCommands(device).length > 0));
  const withoutInputs = $derived(chosen.filter((device) => inputCommands(device).length === 0));
</script>

<div class="inputs-step">
  {#each withInputs as device (device.id)}
    <div class="device">
      <SectionLabel label={device.name} level={3} />
      <RadioGroup
        label={device.name}
        value={deviceInput(draft, device) ?? NONE}
        options={[
          {
            value: NONE,
            label: t(
              inputInCondition(draft, device)
                ? 'activity_editor.input_in_condition'
                : 'activity_editor.no_input',
            ),
          },
          ...inputCommands(device).map((input) => ({ value: input, label: input })),
        ]}
        onchange={(value) =>
          (draft.startSequence = withDeviceInput(
            draft.startSequence,
            device,
            value === NONE ? null : String(value),
          ))}
      />
    </div>
  {:else}
    <p class="note">{t('activity_editor.no_inputs_at_all')}</p>
  {/each}

  {#if withInputs.length > 0 && withoutInputs.length > 0}
    <p class="note">
      {t('activity_editor.without_inputs', {
        names: withoutInputs.map((device) => device.name).join(', '),
      })}
    </p>
  {/if}
</div>

<style>
  .inputs-step {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .device {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
  }
</style>
