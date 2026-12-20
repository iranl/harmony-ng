<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { commandIndex } from '../../../lib/services/devices';
  import HaValueField from '../../devices/HaValueField.svelte';
  import { haValueSpec } from '../../devices/ha-value';
  import type { Activity, Device, RemoteKeyBinding } from '../../../lib/services/types';
  import {
    buildAction,
    commandsOf,
    copyOf,
    deviceById,
    formFor,
    NOTHING,
    sameAction,
    sameForm,
    SLEEP_TIMER_MAX_MINUTES,
    STOP_ACTIVITY,
    stageTarget,
    storedAction,
    startableActivities,
    summarizeBinding,
    withStage,
    type MappingScope,
    type StageKey,
  } from './button-map';
  import { hasOwnPress, type NoneAction } from './binding-source';
  import { commandChoices, deviceOptions } from './command-options';
  import HoldBehaviorCard from './HoldBehaviorCard.svelte';
  import { effectiveHoldBehavior } from '../../devices/hold-behavior';

  /**
   * The binding of one key, stage by stage: the press, the long press and the double press, each
   * a command, an activity, a layer toggle... A screen button or favourite keeps its tap and gets
   * its long and double press only. Shown while the page edits a key.
   */
  interface Props {
    title: string;
    binding: RemoteKeyBinding;
    screenItem: boolean;
    /** What None on the press does when that is not "nothing" (Off ends the activity). */
    pressDefault?: string | null;
    scope: MappingScope;
    screenless: boolean;
    devices: Device[];
    activities: Activity[];
    layerNames: string[];
    /** A device page's keys send that device's commands only. */
    fixedDevice: string | null;
    /** What the key takes from the fallback entry without a binding of its own. */
    inherited: RemoteKeyBinding | null;
    /** What None on the press stores ({@link noneAction}). */
    none: NoneAction;
    /** The button that removes the key's own binding, named for the scope; null for none. */
    clearLabel: string | null;
    onapply: (binding: RemoteKeyBinding) => void;
    onclose: () => void;
  }

  let {
    title,
    binding,
    screenItem,
    pressDefault = null,
    scope,
    screenless,
    devices,
    activities,
    layerNames,
    fixedDevice,
    inherited,
    none,
    clearLabel,
    onapply,
    onclose,
  }: Props = $props();

  // The page mounts the editor for one key: it starts from that key's binding.
  const start = untrack(() => ({
    stage: screenItem ? 'longPress' : 'short',
    draft: copyOf(binding),
  }));
  let stage = $state<StageKey>(start.stage as StageKey);
  let draft = $state<RemoteKeyBinding>(start.draft);
  let form = $state(untrack(() => formAt(start.draft, start.stage as StageKey)));

  const startable = $derived(startableActivities(activities));
  const stages = $derived<SegmentItem[]>([
    ...(screenItem ? [] : [{ id: 'short', label: t('remotes.stage_short') }]),
    { id: 'longPress', label: t('remotes.stage_long') },
    { id: 'doublePress', label: t('remotes.stage_double') },
  ]);
  const commands = $derived(commandsOf(deviceById(devices, form.deviceId) ?? devices[0]));
  const devicesShown = $derived(deviceOptions(devices));
  const overrides = $derived(stage === 'short' && none !== null);
  /** Whether a stage's form was changed: an untouched key is not saved. */
  let changed = false;
  const noneLabel = $derived.by(() => {
    if (stage === 'short' && pressDefault) return pressDefault;
    if (!overrides || !hasOwnPress(inherited)) return t('remotes.action_none');
    const binding = summarizeBinding(inherited, { activities, devices });
    return t('remote_map.action_nothing_override', { binding });
  });
  const actionOptions = $derived<SelectOption[]>([
    { value: 'none', label: noneLabel },
    { value: 'command', label: t('remotes.action_command') },
    ...(scope === 'device'
      ? []
      : [
          { value: 'activity_start', label: t('remotes.action_activity_start') },
          { value: 'activity_stop', label: t('remotes.action_activity_stop') },
          ...(screenItem
            ? []
            : [
                { value: 'help', label: t('remotes.action_help') },
                { value: 'sleep_timer', label: t('remotes.action_sleep_timer') },
                { value: 'layer_toggle', label: t('remotes.action_layer_toggle') },
              ]),
        ]),
    ...(form.action === 'script'
      ? [{ value: 'script', label: t('remote_map.action_script') }]
      : []),
  ]);

  function formAt(of: RemoteKeyBinding, at: StageKey) {
    const fields = formFor(of, at, devices, activities);
    return fixedDevice === null ? fields : { ...fields, deviceId: fixedDevice };
  }

  /** The draft with the stage on screen as the form says; an untouched stage stays as stored. */
  function stashed(): RemoteKeyBinding {
    const existing = stageTarget(draft, stage);
    const opened = formAt(draft, stage);
    if (!sameForm(form, opened)) changed = true;
    const built =
      existing && sameAction(form, opened)
        ? storedAction(existing)
        : buildAction(form, {
            devices,
            existing,
            ignoreDefault: overrides,
            nothing: none === 'stop' ? STOP_ACTIVITY : NOTHING,
          });
    return withStage(draft, stage, built, form, screenless);
  }

  /** Saves the key, unless nothing was changed or an edit was undone. */
  function save(): void {
    const next = stashed();
    if (changed && JSON.stringify(next) !== JSON.stringify(binding)) onapply(next);
    else onclose();
  }

  function selectStage(id: string): void {
    draft = stashed();
    stage = id as StageKey;
    form = formAt(draft, stage);
  }

  const firstCommand = (deviceId: string) =>
    commandsOf(deviceById(devices, deviceId))[0]?.name ?? '';
  const commandOptions = (deviceId: string): SelectOption[] =>
    commandsOf(deviceById(devices, deviceId)).map((c) => ({ value: c.name, label: c.name }));
  const commandsShown = $derived(commandChoices(commands));
  /** What value the picked command takes (docs/API.md 12.4): none for most commands. */
  const valueSpec = $derived(
    haValueSpec(
      deviceById(devices, form.deviceId),
      form.commandIndex === '' ? null : commands[Number(form.commandIndex)],
      devices,
    ),
  );
  const layerValueSpec = (deviceId: string, command: string) => {
    const device = deviceById(devices, deviceId);
    const all = commandsOf(device);
    return haValueSpec(device, all[commandIndex(all, { command })], devices);
  };
  const selectedDevice = $derived(deviceById(devices, form.deviceId) ?? devices[0] ?? null);
  const selectedCommand = $derived(
    form.action === 'command' && form.commandIndex !== ''
      ? (commands[Number(form.commandIndex)] ?? null)
      : null,
  );
  const holdInfo = $derived(effectiveHoldBehavior(selectedDevice, selectedCommand));
  const longMsNum = $derived(
    Number.isFinite(Number(form.longMs)) && Number(form.longMs) > 0 ? Number(form.longMs) : 500,
  );
  const doubleMsNum = $derived(
    Number.isFinite(Number(form.doubleMs)) && Number(form.doubleMs) > 0
      ? Number(form.doubleMs)
      : 280,
  );
</script>

{#snippet commandOf(label: string, which: 'On' | 'Off')}
  <SelectField
    {label}
    bind:value={form[`layer${which}Device`]}
    options={[{ value: '', label: t('remotes.action_none') }, ...devicesShown]}
    onchange={(device) => {
      form[`layer${which}Command`] = firstCommand(device);
      form[`layer${which}Value`] = '';
    }}
  />
  {#if form[`layer${which}Device`]}
    <SelectField
      label={t('remotes.target_command')}
      bind:value={form[`layer${which}Command`]}
      options={commandOptions(form[`layer${which}Device`])}
      onchange={() => (form[`layer${which}Value`] = '')}
    />
    <HaValueField
      spec={layerValueSpec(form[`layer${which}Device`], form[`layer${which}Command`])}
      bind:value={form[`layer${which}Value`]}
    />
  {/if}
{/snippet}

<Sheet open title={`${t('remotes.edit_key')}: ${title}`} closeLabel={t('actions.close')} {onclose}>
  <div class="stack">
    <SegmentedTabs
      label={t('remotes.edit_key')}
      segments={stages}
      selected={stage}
      onselect={selectStage}
    />

    <SelectField
      label={t('remotes.action_type')}
      bind:value={form.action}
      options={actionOptions}
    />

    {#if form.action === 'command' && fixedDevice === null}
      <SelectField
        label={t('remotes.target_device')}
        bind:value={form.deviceId}
        options={devicesShown}
        onchange={(device) => {
          form.commandIndex = firstCommand(device) ? '0' : '';
          form.value = '';
        }}
      />
    {/if}
    {#if form.action === 'command'}
      <SelectField
        label={t('remotes.target_command')}
        bind:value={form.commandIndex}
        options={commandsShown}
        onchange={() => (form.value = '')}
      />
      <HaValueField spec={valueSpec} bind:value={form.value} />
      {#if selectedCommand && holdInfo}
        <p class="hold-hint">
          {t(
            holdInfo.mode === 'auto'
              ? holdInfo.repeats
                ? 'hold_ui.auto_repeats'
                : 'hold_ui.auto_once'
              : holdInfo.repeats
                ? 'hold_ui.explicit_repeats'
                : 'hold_ui.explicit_once',
          )}
        </p>
      {/if}
    {:else if form.action === 'activity_start'}
      <SelectField
        label={t('remotes.target_activity')}
        bind:value={form.activityId}
        options={startable.map((activity) => ({
          value: String(activity.id),
          label: activity.name,
        }))}
      />
    {:else if form.action === 'script'}
      <!-- Kept as stored: hub_rf runs no script (rf_keymap.c), so the editor offers none. -->
      <p class="note">
        {t('remote_map.script_not_run', { script: stageTarget(draft, stage)?.script ?? '' })}
      </p>
    {:else if form.action === 'sleep_timer'}
      <TextField
        type="number"
        label={t('remotes.sleep_minutes')}
        min={0}
        max={SLEEP_TIMER_MAX_MINUTES}
        bind:value={form.sleepMinutes}
      />
    {:else if form.action === 'layer_toggle'}
      <SelectField
        label={t('remotes.target_layer')}
        bind:value={form.layer}
        options={[
          { value: '', label: t('remotes.default_layer_opt') },
          ...layerNames.map((name) => ({ value: name, label: name })),
        ]}
      />
      {@render commandOf(t('remotes.layer_on_cmd'), 'On')}
      {@render commandOf(t('remotes.layer_off_cmd'), 'Off')}
    {/if}

    {#if stage === 'short' && !screenless && !screenItem}
      <SwitchRow label={t('remotes.confirm_press')} bind:checked={form.confirm} />
    {/if}

    {#if stage !== 'short'}
      <HoldBehaviorCard
        compact
        repeats={holdInfo?.repeats ?? true}
        longPressMs={longMsNum}
        doublePressMs={doubleMsNum}
        onchange={({ longPressMs, doublePressMs }) => {
          form.longMs = String(longPressMs);
          form.doubleMs = String(doublePressMs);
        }}
      />
    {/if}

    <div class="footer">
      {#if clearLabel}
        <span class="clear">
          <Button variant="text" onclick={() => onapply({})}>{clearLabel}</Button>
        </span>
      {/if}
      <Button variant="outlined" onclick={onclose}>{t('actions.cancel')}</Button>
      <Button onclick={save}>{t('actions.save')}</Button>
    </div>
  </div>
</Sheet>

<style>
  .stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .hold-hint {
    margin: calc(var(--space-2) * -1) 0 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .footer {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }

  .clear {
    margin-inline-end: auto;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
