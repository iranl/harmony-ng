<script lang="ts">
  import { tick } from 'svelte';
  import trashIcon from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { ActivityStep, Device, StepCondition } from '../../../lib/services/types';
  import { stateSource } from '../../devices/devices';
  import {
    branchesEmpty,
    conditionLeaves,
    conditionText,
    deviceStates,
    leafDevice,
    leafState,
    MAX_CONDITIONS,
    MAX_WAIT_MS,
    neverKnown,
    newLeaf,
    readCondition,
    stateRefused,
    unknownChosen,
    withDevice,
    withMoment,
    withState,
    withWait,
    writeCondition,
    type ConditionForm,
    type ConditionRow,
  } from '../conditions';
  import { conditionLabel } from '../step-rules';
  import SequenceList from './SequenceList.svelte';

  /**
   * An `If` step (docs/UI_DESIGN.md 7.4): what the Hub checks when the switch reaches it, the steps
   * it sends when that is so and when it is not, and which of the two when it cannot know. A
   * condition with groups in groups is shown as text and kept; its branches can still be edited.
   */
  interface Props {
    step: ActivityStep;
    /** The step's number, which those of the steps in its branches start with. */
    name: string;
    devices: Device[];
    inventory?: readonly Device[];
    background: boolean;
    turnsOff: boolean;
    rules: boolean;
    onchange: (step: ActivityStep) => void;
  }

  let { step, name, devices, inventory, background, turnsOff, rules, onchange }: Props = $props();

  const trash = phosphorPaths(trashIcon);
  const form = $derived(readCondition(step.when));
  const empty = $derived(branchesEmpty(step));
  let rowElements = $state<HTMLElement[]>([]);

  const find = (leaf: StepCondition) => devices.find((device) => device.id === leafDevice(leaf));

  function setForm(next: ConditionForm): void {
    onchange({ ...step, when: writeCondition(next) });
  }

  /** Adds or deletes a state, whose button can go with it: the focus goes to the state `at`. */
  async function setRows(of: ConditionForm, rows: ConditionRow[], at: number): Promise<void> {
    setForm({ ...of, rows });
    await tick();
    rowElements[at]?.querySelector('select')?.focus();
  }

  function setRow(of: ConditionForm, index: number, change: Partial<ConditionRow>): void {
    setForm({ ...of, rows: of.rows.map((row, i) => (i === index ? { ...row, ...change } : row)) });
  }

  function deviceOptions(leaf: StepCondition): SelectOption[] {
    const id = leafDevice(leaf);
    return [
      ...(find(leaf)
        ? []
        : [
            {
              value: id,
              label: t(
                id === '' ? 'activity_editor.pick_device' : 'activity_editor.deleted_device',
              ),
            },
          ]),
      ...devices.map((device) => ({ value: device.id, label: device.name })),
    ];
  }

  /** What the device can show, and the stored state when it is something else. */
  function stateOptions(leaf: StepCondition): SelectOption[] {
    const device = find(leaf);
    const offered = device ? deviceStates(device) : [];
    const stored = leafState(leaf);
    return (offered.includes(stored) ? offered : [...offered, stored]).map((value) => ({
      value,
      label: conditionLabel(value),
    }));
  }

  /** The condition shown as text names what the Hub no longer has, which stops the save. */
  const broken = $derived(
    conditionLeaves(step.when).some((leaf) => {
      const device = (inventory ?? devices).find(({ id }) => id === leafDevice(leaf));
      return !device || stateRefused(leaf, device);
    }),
  );

  /** What to know about the state: that the Hub never knows it, or only guesses it. */
  function stateNote(leaf: StepCondition): string | undefined {
    const device = find(leaf);
    if (!device || stateRefused(leaf, device)) return undefined;
    if (neverKnown(leaf, device)) return t('activity_editor.condition_never_known');
    if (leaf.assumed === true) return t('activity_editor.condition_assumed');
    if (stateSource(device) === 'bt_link' && (leaf.is === 'on' || leaf.is === 'off')) {
      return t('activity_editor.condition_bt_link');
    }
    return undefined;
  }

  const unknownOptions = $derived<SelectOption[]>([
    ...(unknownChosen(step)
      ? []
      : [{ value: step.on_unknown ?? '', label: t('activity_editor.condition_unknown_pick') }]),
    { value: 'then', label: t('activity_editor.condition_unknown_then') },
    { value: 'else', label: t('activity_editor.condition_unknown_else') },
  ]);
</script>

<div class="condition">
  {#if form}
    {#if form.rows.length > 1}
      <SelectField
        label={t('activity_editor.condition_mode')}
        options={[
          { value: 'all', label: t('activity_editor.condition_all') },
          { value: 'any', label: t('activity_editor.condition_any') },
        ]}
        value={form.mode}
        onchange={(mode) => setForm({ ...form, mode: mode === 'any' ? 'any' : 'all' })}
      />
    {/if}
    {#each form.rows as { negated, leaf }, index (index)}
      {@const device = find(leaf)}
      {@const refused = device !== undefined && stateRefused(leaf, device)}
      {@const note = stateNote(leaf)}
      <div
        class="row"
        role="group"
        bind:this={rowElements[index]}
        aria-label={t('activity_editor.condition_row', { position: index + 1 })}
      >
        <div class="fields">
          <!-- `data-missing`: as in StepRow, where the editor takes the user when Save stops. -->
          <div class="wide" data-missing={!device}>
            <SelectField
              label={t('terms.device')}
              options={deviceOptions(leaf)}
              value={leafDevice(leaf)}
              onchange={(id) => setRow(form, index, { leaf: withDevice(leaf, id) })}
            />
          </div>
          <SelectField
            label={t('activity_editor.condition_compare')}
            options={[
              { value: 'is', label: t('activity_editor.condition_is') },
              { value: 'is_not', label: t('activity_editor.condition_is_not') },
            ]}
            value={negated ? 'is_not' : 'is'}
            onchange={(value) => setRow(form, index, { negated: value === 'is_not' })}
          />
          <div data-missing={refused}>
            <SelectField
              label={t('activity_editor.condition_state')}
              options={stateOptions(leaf)}
              value={leafState(leaf)}
              error={refused ? t('activity_editor.condition_state_refused') : undefined}
              onchange={(state) => setRow(form, index, { leaf: withState(leaf, state) })}
            />
          </div>
          <div class="wide">
            <SelectField
              label={t('activity_editor.condition_when')}
              options={[
                { value: 'start', label: t('activity_editor.condition_at_start') },
                { value: 'now', label: t('activity_editor.condition_now') },
              ]}
              value={leaf.at === 'start' ? 'start' : 'now'}
              onchange={(moment) =>
                setRow(form, index, { leaf: withMoment(leaf, moment === 'start') })}
            />
          </div>
          {#if leaf.at !== 'start' && leaf.is !== 'available'}
            <div class="wide">
              <Stepper
                label={t('activity_editor.condition_wait')}
                value={(leaf.wait_ms ?? 0) / 1000}
                min={0}
                max={MAX_WAIT_MS / 1000}
                hint={t('activity_editor.condition_wait_hint')}
                onchange={(seconds) =>
                  setRow(form, index, { leaf: withWait(leaf, Math.round(seconds * 1000)) })}
              />
            </div>
          {/if}
        </div>
        {#if form.rows.length > 1}
          <IconButton
            variant="ghost"
            aria-label={t('activity_editor.condition_delete', { position: index + 1 })}
            onclick={() =>
              void setRows(
                form,
                form.rows.filter((_, i) => i !== index),
                Math.min(index, form.rows.length - 2),
              )}
          >
            {#snippet icon()}<Icon paths={trash} size={20} />{/snippet}
          </IconButton>
        {/if}
        {#if note}<p class="note">{note}</p>{/if}
      </div>
    {/each}
    {#if form.rows.length < MAX_CONDITIONS}
      <div>
        <Button
          variant="tonal"
          size="small"
          onclick={() =>
            void setRows(
              form,
              [...form.rows, { negated: false, leaf: newLeaf(devices) }],
              form.rows.length,
            )}
        >
          {t('activity_editor.condition_add')}
        </Button>
      </div>
    {/if}
  {:else}
    <p class="note" data-missing={broken} tabindex="-1">
      <strong>{conditionText(step.when, inventory ?? devices)}</strong>
      {t(broken ? 'activity_editor.condition_broken' : 'activity_editor.condition_kept')}
    </p>
  {/if}

  <div data-missing={!unknownChosen(step)}>
    <SelectField
      label={t('activity_editor.condition_unknown')}
      options={unknownOptions}
      value={step.on_unknown ?? ''}
      hint={t('activity_editor.condition_unknown_hint')}
      onchange={(on_unknown) => onchange({ ...step, on_unknown })}
    />
  </div>

  {@render branch('then', t('activity_editor.condition_then'))}
  {@render branch('else', t('activity_editor.condition_else'))}
</div>

{#snippet branch(key: 'then' | 'else', label: string)}
  <!-- One step in either list is enough: the first list is where Save sends the user. -->
  {@const full = t('activity_editor.condition_branch', { position: name, branch: label })}
  <section class="branch" aria-label={full} data-missing={empty && key === 'then'}>
    <h3>{label}</h3>
    <SequenceList
      label={full}
      bind:steps={() => step[key] ?? [], (steps) => onchange({ ...step, [key]: steps })}
      {devices}
      {inventory}
      {background}
      {turnsOff}
      {rules}
      branchOf={name}
    />
  </section>
{/snippet}

<style>
  .condition {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    min-width: 0;
  }

  .row {
    container-type: inline-size;
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2) var(--space-3);
  }

  .row + .row {
    padding-top: var(--space-4);
    border-top: 1px solid var(--outline);
  }

  .fields {
    display: grid;
    flex: 1 1 100%;
    grid-template-columns: repeat(auto-fill, minmax(128px, 1fr));
    align-items: start;
    gap: var(--space-3);
    min-width: 0;
  }

  .wide {
    grid-column: span 2;
    min-width: 0;
  }

  .note {
    flex-basis: 100%;
    margin: 0;
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }

  .branch {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    min-width: 0;
    padding-inline-start: var(--space-3);
    border-inline-start: 2px solid var(--outline);
  }

  h3 {
    margin: 0;
    font-size: var(--size-row);
    font-weight: 500;
  }
  /* A small phone, or a branch on a larger one: one field a line, as a stepper needs more than half. */
  @container (max-width: 290px) {
    .fields {
      grid-template-columns: minmax(0, 1fr);
    }

    .wide {
      grid-column: auto;
    }
  }
</style>
