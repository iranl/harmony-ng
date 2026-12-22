<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import RadioGroup from '../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import {
    commandStep,
    deleteCommand,
    MACRO_LIMITS,
    macroTargets,
    saveMacro,
  } from '../../lib/services/commands';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { CommandClass, Device, DeviceCommand, MacroStep } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import type { CommandSender } from './command-sender.svelte';
  import { deviceCommands, holdClassOf, holdClassOptions } from './devices';

  /**
   * A sequence of the device's commands, on any of its transports, and waits (docs/API.md 3.5,
   * `transport: "macro"`), for administrators: new while `macro` is null, else that sequence.
   */
  interface Props {
    device: Device;
    open: boolean;
    macro: DeviceCommand | null;
    onclose: () => void;
    sender: Pick<CommandSender, 'send'>;
    http?: Pick<HubHttpClient, 'post'>;
    inventory?: Pick<InventoryStore, 'load'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    device,
    open,
    macro,
    onclose,
    sender,
    http = appHubHttp,
    inventory = appInventory(),
    snackbar = appSnackbar(),
  }: Props = $props();

  const targets = $derived(macroTargets(deviceCommands(device).map(({ command }) => command)));
  const targetOptions = $derived(
    targets.map((target, index) => ({
      value: String(index),
      label: target.transport ? `[${target.transport.toUpperCase()}] ${target.name}` : target.name,
    })),
  );

  let name = $state('');
  let oldName = $state('');
  let commandId = $state('');
  let holdClass = $state<CommandClass>('auto');
  let steps = $state<MacroStep[]>([]);
  let error = $state('');
  let saving = $state(false);

  // Each opening starts from the saved sequence, or from the device's first command.
  $effect.pre(() => {
    if (!open) return;
    const saved = macro;
    untrack(() => {
      name = oldName = saved?.name ?? '';
      commandId = saved?.id !== undefined ? String(saved.id) : '';
      holdClass = holdClassOf(saved);
      steps = saved?.macroSteps?.map((step) => ({ ...step })) ?? [];
      if (steps.length === 0 && targets.length > 0) steps = [commandStep(targets[0])];
      error = '';
    });
  });

  const full = $derived(steps.length >= MACRO_LIMITS.steps);

  function addCommand(): void {
    if (targets.length === 0) error = t('commands.no_base_commands');
    else steps = [...steps, commandStep(targets[0])];
  }

  function move(index: number, by: number): void {
    const next = [...steps];
    [next[index], next[index + by]] = [next[index + by], next[index]];
    steps = next;
  }

  function update(index: number, change: Partial<MacroStep>): void {
    steps = steps.map((step, i) => (i === index ? { ...step, ...change } : step));
  }

  /** The target a command step sends: by its id, else by its name and transport. */
  function targetOf(step: MacroStep): string {
    const index = targets.findIndex((target) =>
      step.commandId
        ? String(target.id) === step.commandId
        : step.command === target.name && (!step.transport || step.transport === target.transport),
    );
    return index >= 0 ? String(index) : '';
  }

  function retarget(index: number, value: string): void {
    const target = targets[Number(value)];
    if (!target) return;
    steps = steps.map((step, i) =>
      i === index
        ? {
            ...commandStep(target),
            hold: step.hold ?? 0,
            ...(step.stopOnError && { stopOnError: true }),
          }
        : step,
    );
  }

  /** A whole number in `[min, max]` from a field, or undefined while the field is not one. */
  function whole(event: Event, [min, max]: readonly [number, number]): number | undefined {
    const raw = (event.currentTarget as HTMLInputElement).value.trim();
    const value = Number(raw);
    return raw === '' || !Number.isFinite(value)
      ? undefined
      : Math.max(min, Math.min(max, Math.round(value)));
  }

  async function run(work: () => Promise<void>): Promise<void> {
    saving = true;
    error = '';
    try {
      await work();
      void inventory.load();
    } catch (failure) {
      error = errorMessage(failure);
    } finally {
      saving = false;
    }
  }

  function save(andTest: boolean): Promise<void> {
    const trimmed = name.trim();
    if (trimmed === '' || steps.length === 0) {
      error = t('commands.need_name_and_step');
      return Promise.resolve();
    }
    return run(async () => {
      const draft = { name: trimmed, oldName, commandId, commandClass: holdClass, steps };
      commandId = await saveMacro(http, device.id, draft);
      oldName = trimmed;
      if (andTest) {
        // The sheet stays open, for another try; the status line says what went out.
        await sender.send(device, {
          name: trimmed,
          transport: 'macro',
          ...(commandId && { id: commandId }),
        });
      } else {
        onclose();
        snackbar.show(t('commands.saved'));
      }
    });
  }

  function remove(): Promise<void> {
    return run(async () => {
      await deleteCommand(http, device.id, {
        name: oldName,
        transport: 'macro',
        ...(commandId && { id: commandId }),
      });
      onclose();
      snackbar.show(t('commands.deleted'));
    });
  }
</script>

<Sheet
  {open}
  title={oldName ? t('commands.edit_macro') : t('commands.new_macro')}
  closeLabel={t('actions.close')}
  {onclose}
>
  <div class="stack">
    {#if error}<Banner tone="error" message={error} />{/if}
    <TextField
      label={t('commands.name_label')}
      placeholder={t('commands.macro_name_placeholder')}
      bind:value={name}
    />
    <RadioGroup
      label={t('commands.hold_class_label')}
      options={holdClassOptions()}
      bind:value={holdClass}
    />
    <p class="hint">{t('commands.macro_steps_hint')}</p>
    <div class="row">
      <Button size="small" variant="tonal" disabled={full} onclick={addCommand}>
        {t('commands.add_cmd_step')}
      </Button>
      <Button
        size="small"
        variant="outlined"
        disabled={full}
        onclick={() => (steps = [...steps, { type: 'delay', delay: 500 }])}
      >
        {t('commands.add_delay_step')}
      </Button>
    </div>

    <ol class="steps">
      {#each steps as step, index (index)}
        <li class="step">
          <div class="step-head">
            <SectionLabel level={3} label={`#${index + 1}`} />
            <div class="row">
              <Button
                size="small"
                variant="text"
                disabled={index === 0}
                onclick={() => move(index, -1)}
              >
                {t('commands.move_up')}
              </Button>
              <Button
                size="small"
                variant="text"
                disabled={index === steps.length - 1}
                onclick={() => move(index, 1)}
              >
                {t('commands.move_down')}
              </Button>
              <Button
                size="small"
                variant="text"
                onclick={() => (steps = steps.filter((_, i) => i !== index))}
              >
                {t('commands.remove_step')}
              </Button>
            </div>
          </div>
          {#if step.type === 'delay'}
            <TextField
              type="number"
              label={t('commands.delay_ms_label')}
              min={MACRO_LIMITS.delay[0]}
              max={MACRO_LIMITS.delay[1]}
              step={50}
              value={String(step.delay ?? 500)}
              oninput={(event) => {
                const delay = whole(event, MACRO_LIMITS.delay);
                if (delay !== undefined) update(index, { delay });
              }}
            />
          {:else}
            <SelectField
              label={t('commands.step_command_label')}
              options={targetOptions}
              value={targetOf(step)}
              onchange={(value) => retarget(index, value)}
            />
            <TextField
              type="number"
              label={t('commands.hold_ms_label')}
              min={MACRO_LIMITS.hold[0]}
              max={MACRO_LIMITS.hold[1]}
              step={50}
              value={String(step.hold ?? 0)}
              oninput={(event) => {
                const hold = whole(event, MACRO_LIMITS.hold);
                if (hold !== undefined) update(index, { hold });
              }}
            />
          {/if}
        </li>
      {/each}
    </ol>

    <div class="row footer">
      {#if oldName}
        <Button variant="text" loading={saving} onclick={() => void remove()}>
          {t('commands.remove')}
        </Button>
      {/if}
      <Button variant="outlined" loading={saving} onclick={() => void save(true)}>
        {t('commands.save_and_test')}
      </Button>
      <Button loading={saving} onclick={() => void save(false)}>{t('actions.save')}</Button>
    </div>
  </div>
</Sheet>

<style>
  .stack,
  .steps {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .steps {
    gap: var(--space-3);
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .step {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-md);
    background: var(--surface);
  }

  .row,
  .step-head {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-1);
  }

  .step-head {
    justify-content: space-between;
  }

  .footer {
    justify-content: flex-end;
  }

  .hint {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm);
  }
</style>
