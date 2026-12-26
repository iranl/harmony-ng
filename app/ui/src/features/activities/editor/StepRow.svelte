<script lang="ts">
  import downIcon from '@phosphor-icons/core/assets/regular/arrow-down.svg?raw';
  import upIcon from '@phosphor-icons/core/assets/regular/arrow-up.svg?raw';
  import trashIcon from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { commandIndex, commandOf, commandSlot } from '../../../lib/services/devices';
  import type { ActivityStep, Device } from '../../../lib/services/types';
  import HaValueField from '../../devices/HaValueField.svelte';
  import { bindingValueSpec, formValue, valueText } from '../../devices/ha-value';
  import { commandChoices } from '../../settings/remotes/command-options';
  import {
    commandMissing,
    commandStep,
    DEFAULT_DELAY_MS,
    DEFAULT_HOLD_MS,
    delayStep,
    MAX_DELAY_MS,
    MAX_HOLD_MS,
    stepKind,
    switchedStep,
    withCommand,
    type StepKind,
  } from '../sequence';
  import { powersDevice, stepPowers, withoutLostWait } from '../step-rules';
  import ConditionStep from './ConditionStep.svelte';
  import StepRules from './StepRules.svelte';

  /**
   * One step of a sequence (docs/UI_INVENTORY.md 6.10): a device command tapped or held, with the
   * wait after it; a delay; the Switched point; or an If step with its condition and the steps of its
   * branches (ConditionStep). Every change goes out through `onchange` as a new step that keeps the
   * fields this row does not show.
   */
  interface Props {
    step: ActivityStep;
    /** 1-based, for the names of the row's buttons. */
    position: number;
    count: number;
    /** The devices a command step can use, the activity's first. */
    devices: Device[];
    /**
     * Every device of the Hub, for the value a Combined device's `ha` command takes from the
     * Home Assistant device it points at (3.10); `devices` when not given.
     */
    inventory?: readonly Device[];
    /** Offers the Switched point, which only activity sequences have. */
    switched?: boolean;
    /** The step comes after the Switched point, so it runs in the background. */
    background?: boolean;
    /** The step's sequence turns devices off. */
    turnsOff?: boolean;
    /** Offers when the step is done and what its failure does (capability `fsm`). */
    rules?: boolean;
    /** Lets an If step be edited (capability `step_conditions`); without it, it is only shown. */
    conditions?: boolean;
    /** The number of the If step whose branch the step is in (SequenceList). */
    branchOf?: string;
    /** Whether the line with those choices is unfolded. */
    unfolded?: boolean;
    onchange: (step: ActivityStep) => void;
    onmove: (delta: -1 | 1) => void;
    ondelete: () => void;
  }

  let {
    step,
    position,
    count,
    devices,
    inventory,
    switched = true,
    background = false,
    turnsOff = false,
    rules = false,
    conditions = false,
    branchOf,
    unfolded = $bindable(false),
    onchange,
    onmove,
    ondelete,
  }: Props = $props();

  const paths = {
    up: phosphorPaths(upIcon),
    down: phosphorPaths(downIcon),
    trash: phosphorPaths(trashIcon),
  };

  /** "2", or "2.1" in a branch of step 2: what the row's fields and buttons are named by. */
  const name = $derived(branchOf === undefined ? String(position) : `${branchOf}.${position}`);
  const kind = $derived(stepKind(step));
  const device = $derived(devices.find((candidate) => candidate.id === step.deviceId));
  // A raw Bluetooth code (`HID:...`) is always tapped (docs/API.md 4.6).
  const canHold = $derived(kind === 'command' && step.type !== 'BTCommand');
  const held = $derived((step.hold ?? 0) > 0);
  /** What value the step's command takes (docs/API.md 12.4): none for most commands. */
  const valueSpec = $derived(
    kind === 'command' ? bindingValueSpec(device, step, inventory ?? devices) : null,
  );
  // The field's own text while it is typed in: a step keeps a number, and "6" on the way to "60"
  // or an emptied field must not be put back from it. It holds only for the step it made: the
  // rows are kept by place, so a moved step comes with its own value.
  const valueKey = (of: ActivityStep) => JSON.stringify([of.deviceId, of.command, of.value]);
  let typed = $state<{ key: string; text: string } | null>(null);
  const valueShown = $derived(
    typed?.key === valueKey(step) ? typed.text : valueText(valueSpec, step.value),
  );

  /** The step with the value the field shows; none while the field is empty or out of range. */
  function setValue(text: string): void {
    const next: ActivityStep = { ...step };
    delete next.value;
    Object.assign(next, formValue(valueSpec, step.value, text));
    typed = { key: valueKey(next), text };
    onchange(next);
  }

  const kindOptions = $derived<SelectOption[]>([
    { value: 'command', label: t('activity_editor.step_command') },
    { value: 'delay', label: t('activity_editor.step_delay') },
    ...((switched && branchOf === undefined) || kind === 'switched'
      ? [{ value: 'switched', label: t('activity_editor.step_switched') }]
      : []),
  ]);
  // A step with no device, or one the Hub no longer has, shows that rather than the first device.
  const deviceOptions = $derived<SelectOption[]>([
    ...(!step.deviceId
      ? [{ value: '', label: t('activity_editor.pick_device') }]
      : device
        ? []
        : [{ value: step.deviceId, label: t('activity_editor.deleted_device') }]),
    ...devices.map((candidate) => ({ value: candidate.id, label: candidate.name })),
  ]);
  /**
   * The device's commands, each picked by its place: one name can be on two transports (a
   * combined device, docs/API.md 3.10), which the label then names.
   */
  const commands = $derived((device?.commands ?? []).map(commandOf));
  /** The command the step names (commandIndex), -1 for none or one the device no longer has. */
  const picked = $derived(step.command ? commandIndex(commands, step) : -1);
  /** A command the device no longer has (or a raw code): its own entry until another is picked. */
  const KEPT = 'kept';
  const commandOptions = $derived.by<SelectOption[]>(() => {
    const current = step.command ?? '';
    const kept = current !== '' && picked < 0 ? [{ value: KEPT, label: current }] : [];
    const empty = current === '' ? [{ value: '', label: t('activity_editor.pick_command') }] : [];
    // The Hub powers the devices itself whichever branch runs, and takes no command there that does.
    const offered = commandChoices(commands).filter(
      (_, index) =>
        branchOf === undefined ||
        index === picked ||
        !device ||
        !powersDevice(device, commands[index]!),
    );
    return [...empty, ...kept, ...offered];
  });
  const powers = $derived(
    branchOf !== undefined &&
      kind === 'command' &&
      device !== undefined &&
      stepPowers(step, device),
  );
  const commandShown = $derived(picked >= 0 ? String(picked) : step.command ? KEPT : '');

  /**
   * The step sending the command at that place. A command on a transport keeps its id, transport
   * and plugin, so that the Hub sends that one and not the first of its name; another command,
   * even of the same name, drops the old one's fixed value (docs/API.md 12.4).
   */
  function setCommand(choice: string): void {
    if (choice === '' || choice === KEPT) return;
    const index = Number(choice);
    const command = commands[index];
    if (!device || !command) return;
    const next = withCommand(step, step.deviceId ?? '', command.name);
    if (index !== picked) delete next.value;
    if (typeof command.transport === 'string' && command.transport !== '')
      Object.assign(next, commandSlot(command));
    onchange(withoutLostWait(next, device));
  }

  function setKind(next: string): void {
    if (next === kind) return;
    const first = devices[0];
    const fresh: Record<Exclude<StepKind, 'if'>, () => ActivityStep> = {
      command: () => commandStep(first?.id ?? '', ''),
      delay: () => delayStep(),
      switched: () => switchedStep(),
    };
    onchange(fresh[next as keyof typeof fresh]());
  }

  function setDevice(id: string): void {
    onchange(withCommand(step, id, ''));
  }

  function setPress(press: string): void {
    const tap = { ...step };
    delete tap.hold;
    onchange(press === 'hold' ? { ...step, hold: DEFAULT_HOLD_MS } : tap);
  }

  const seconds = (ms: number): number => Math.round(ms / 100) / 10;
</script>

<li class="step" class:nested={branchOf !== undefined} class:branches={kind === 'if'}>
  <div class="fields">
    {#if kind === 'if'}
      <div class="condition">
        <p class="note">
          <strong>{t('activity_editor.step_if', { position: name })}</strong>
          {t(conditions ? 'activity_editor.if_help' : 'activity_editor.if_note')}
        </p>
        {#if conditions}
          <ConditionStep
            {step}
            {name}
            {devices}
            {inventory}
            {background}
            {turnsOff}
            {rules}
            {onchange}
          />
        {/if}
      </div>
    {:else}
      <SelectField
        label={t('activity_editor.step_kind', { position: name })}
        options={kindOptions}
        value={kind}
        onchange={setKind}
      />
    {/if}
    {#if kind === 'command'}
      <!-- `data-missing`: where the editor takes the user when Save finds the step incomplete. -->
      <div class="wide" data-missing={!device}>
        <SelectField
          label={t('terms.device')}
          options={deviceOptions}
          value={step.deviceId ?? ''}
          onchange={setDevice}
        />
      </div>
      <div class="wide" data-missing={commandMissing(step) || powers}>
        <SelectField
          label={t('terms.command')}
          options={commandOptions}
          value={commandShown}
          error={powers ? t('activity_editor.condition_power') : undefined}
          onchange={setCommand}
        />
      </div>
      {#if valueSpec}
        <div class="wide">
          <HaValueField spec={valueSpec} value={valueShown} onchange={setValue} changes={false} />
        </div>
      {/if}
      {#if canHold}
        <SelectField
          label={t('activity_editor.press')}
          options={[
            { value: 'tap', label: t('activity_editor.press_tap') },
            { value: 'hold', label: t('activity_editor.press_hold') },
          ]}
          value={held ? 'hold' : 'tap'}
          onchange={setPress}
        />
      {/if}
      {#if canHold && held}
        <Stepper
          label={t('activity_editor.hold_seconds')}
          value={seconds(step.hold ?? DEFAULT_HOLD_MS)}
          min={0.1}
          max={MAX_HOLD_MS / 1000}
          step={0.1}
          onchange={(value) => onchange({ ...step, hold: Math.round(value * 1000) })}
        />
      {/if}
      <Stepper
        label={t('activity_editor.wait_after')}
        value={step.delay ?? 0}
        min={0}
        max={MAX_DELAY_MS}
        step={50}
        onchange={(delay) => onchange({ ...step, delay })}
      />
      {#if rules && !commandMissing(step)}
        <div class="rules">
          <StepRules
            {step}
            {device}
            {background}
            powerSteps={!switched}
            {turnsOff}
            bind:unfolded
            {onchange}
          />
        </div>
      {/if}
    {:else if kind === 'delay'}
      <Stepper
        label={t('activity_editor.delay_ms')}
        value={step.delay ?? DEFAULT_DELAY_MS}
        min={50}
        max={MAX_DELAY_MS}
        step={50}
        onchange={(delay) => onchange({ ...step, delay })}
      />
    {:else if kind === 'switched'}
      <p class="note">{t('activity_editor.switched_note')}</p>
    {/if}
  </div>
  <div class="actions">
    <IconButton
      variant="ghost"
      aria-label={t('activity_editor.step_up', { position: name })}
      disabled={position === 1}
      onclick={() => onmove(-1)}
    >
      {#snippet icon()}<Icon paths={paths.up} size={20} />{/snippet}
    </IconButton>
    <IconButton
      variant="ghost"
      aria-label={t('activity_editor.step_down', { position: name })}
      disabled={position === count}
      onclick={() => onmove(1)}
    >
      {#snippet icon()}<Icon paths={paths.down} size={20} />{/snippet}
    </IconButton>
    <IconButton
      variant="ghost"
      aria-label={t('activity_editor.step_delete', { position: name })}
      onclick={ondelete}
    >
      {#snippet icon()}<Icon paths={paths.trash} size={20} />{/snippet}
    </IconButton>
  </div>
</li>

<style>
  .step {
    container-type: inline-size;
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-3);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
    list-style: none;
  }

  /* Two columns on a phone: the device and the command take a whole line, the short fields half. */
  .fields {
    display: grid;
    flex: 1 1 320px;
    grid-template-columns: repeat(auto-fill, minmax(128px, 1fr));
    align-items: end;
    gap: var(--space-3);
    min-width: 0;
  }

  .wide {
    grid-column: span 2;
    min-width: 0;
  }

  /* The fold has a row's padding of its own: its text lines up with the fields. */
  .rules {
    grid-column: 1 / -1;
    min-width: 0;
    margin: calc(-1 * var(--space-3)) calc(-1 * var(--space-4));
  }

  .note {
    grid-column: span 2;
    margin: 0;
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }

  .condition {
    display: flex;
    flex-direction: column;
    grid-column: 1 / -1;
    gap: var(--space-4);
    min-width: 0;
  }

  /* A step in a branch: a line under it instead of a card in the card. */
  .nested {
    padding: 0 0 var(--space-3);
    border-bottom: 1px solid var(--outline);
    border-radius: 0;
  }

  /* Under the lists of an If step, a line keeps its own buttons apart from theirs. */
  .branches > .fields,
  .branches > .actions {
    flex-basis: 100%;
  }

  .branches > .actions {
    padding-top: var(--space-2);
    border-top: 1px solid var(--outline);
  }

  .nested .rules {
    margin-inline: calc(-1 * var(--space-3));
  }

  .actions {
    display: flex;
    gap: var(--space-1);
  }

  /* A small phone, or a branch on a larger one: one field a line, as a stepper needs more than half. */
  @container (max-width: 290px) {
    .fields {
      grid-template-columns: minmax(0, 1fr);
    }

    .wide,
    .note {
      grid-column: auto;
    }
  }
</style>
