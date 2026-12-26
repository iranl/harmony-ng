<script lang="ts">
  import trashIcon from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { Device } from '../../../lib/services/types';
  import type { DeviceForm, DeviceKinds } from './device-form';
  import {
    hasInputMenu,
    inputCommands,
    inputProblems,
    INPUTS_MAX,
    INPUT_NAME_MAX_BYTES,
  } from './device-inputs';

  /**
   * A device's inputs (docs/API.md 3.2, docs/ACTIVITY_FSM_DESIGN.md section 5, legacy
   * `device_inputs.js`): a row per input, its name and the command that selects it, checked as
   * the Hub checks them. A Home Assistant device's come from its input select: shown, not edited.
   */
  interface Props {
    device: Device;
    kinds: DeviceKinds;
    form: DeviceForm;
    /** The Hub's refusal of the list last saved, on the row it names, or on the list. */
    refusal?: { row?: number; text: string } | null;
  }

  let { device, kinds, form = $bindable(), refusal = null }: Props = $props();

  const commands = $derived(inputCommands(device));
  const problems = $derived(inputProblems(form.inputs, commands, hasInputMenu(device)));
  const trashPaths = phosphorPaths(trashIcon);

  /** The commands a row offers: the device's, and the one it names when the device lacks it. */
  function commandOptions(command: string) {
    const names = command && !commands.includes(command) ? [command, ...commands] : commands;
    return [
      { value: '', label: t('device_inputs.command_choose') },
      ...names.map((name) => ({ value: name, label: name })),
    ];
  }

  function remove(index: number): void {
    form.inputs = form.inputs.filter((_, other) => other !== index);
  }
</script>

<section aria-labelledby="ds-inputs">
  <SectionLabel label={t('device_settings.inputs')} id="ds-inputs" />
  {#if kinds.ha}
    <p class="help">{t('device_inputs.ha')}</p>
    {#if form.inputs.length > 0}
      <ListGroup labelledby="ds-inputs">
        {#each form.inputs as input, index (index)}
          <ListRow title={input.name} subtitle={input.command} />
        {/each}
      </ListGroup>
    {:else}
      <p class="help">{t('device_inputs.none')}</p>
    {/if}
  {:else}
    <p class="help">{t('device_inputs.help')}</p>
    {#if form.inputs.length === 0}
      <p class="help">{t('device_inputs.none')}</p>
    {/if}
    {#each form.inputs as input, index (index)}
      {@const row = problems.rows[index]}
      <fieldset class="row">
        <legend>{t('device_inputs.row', { n: index + 1 })}</legend>
        <div class="fields">
          <TextField
            label={t('device_inputs.name')}
            autocomplete="off"
            maxlength={INPUT_NAME_MAX_BYTES}
            error={row?.name ?? (refusal?.row === index ? refusal.text : undefined)}
            bind:value={input.name}
          />
          <SelectField
            label={t('device_inputs.command')}
            options={commandOptions(input.command)}
            error={row?.command}
            bind:value={input.command}
          />
          <IconButton
            variant="ghost"
            aria-label={t('device_inputs.remove', { n: index + 1 })}
            icon={trashGlyph}
            onclick={() => remove(index)}
          />
        </div>
      </fieldset>
    {/each}
    {#if problems.list || (refusal && refusal.row === undefined)}
      <p class="problem" role="alert">{problems.list ?? refusal?.text}</p>
    {/if}
    <div class="actions">
      <Button
        variant="tonal"
        disabled={form.inputs.length >= INPUTS_MAX}
        onclick={() => (form.inputs = [...form.inputs, { name: '', command: '' }])}
      >
        {t('device_inputs.add')}
      </Button>
    </div>
  {/if}
</section>

{#snippet trashGlyph()}<Icon paths={trashPaths} />{/snippet}

<style>
  .help,
  .problem {
    margin: 0 0 var(--space-3);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .problem {
    color: var(--error);
  }

  .row {
    margin: 0 0 var(--space-3);
    padding: 0;
    border: 0;
  }

  legend {
    padding: 0;
    margin-bottom: var(--space-1);
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }

  .fields {
    display: grid;
    grid-template-columns: 1fr 1fr auto;
    align-items: start;
    gap: var(--space-2);
  }

  .fields > :global(:last-child) {
    margin-top: var(--space-5);
  }

  /* A phone: the name over the command, the remove button beside the name. */
  @media (max-width: 599px) {
    .fields {
      grid-template-columns: 1fr auto;
    }

    .fields > :global(:nth-child(2)) {
      grid-column: 1;
      grid-row: 2;
    }

    .fields > :global(:last-child) {
      grid-column: 2;
      grid-row: 1;
    }
  }

  .actions {
    display: flex;
  }
</style>
