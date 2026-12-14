<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Activity, Device, RemoteKeyBinding } from '../../../lib/services/types';
  import {
    buildAction,
    commandsOf,
    copyOf,
    deviceById,
    formFor,
    stageTarget,
    startableActivities,
    withStage,
    type MappingScope,
    type StageKey,
  } from './button-map';
  import { DOUBLE_PRESS_MS, LONG_PRESS_MS } from './remote-config';

  /**
   * The binding of one key, stage by stage: the press, the long press and the double press, each
   * a command, an activity, a layer toggle... A screen button or favourite keeps its tap and gets
   * its long and double press only. Shown while the page edits a key.
   */
  interface Props {
    title: string;
    binding: RemoteKeyBinding;
    screenItem: boolean;
    scope: MappingScope;
    bluetooth: boolean;
    screenless: boolean;
    devices: Device[];
    activities: Activity[];
    layerNames: string[];
    onapply: (binding: RemoteKeyBinding) => void;
    onclose: () => void;
  }

  let {
    title,
    binding,
    screenItem,
    scope,
    bluetooth,
    screenless,
    devices,
    activities,
    layerNames,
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
  let form = $state(
    untrack(() => formFor(start.draft, start.stage as StageKey, devices, activities)),
  );

  const startable = $derived(startableActivities(activities));
  const stages = $derived<SegmentItem[]>([
    ...(screenItem ? [] : [{ id: 'short', label: t('remotes.stage_short') }]),
    { id: 'longPress', label: t('remotes.stage_long') },
    { id: 'doublePress', label: t('remotes.stage_double') },
  ]);
  const commands = $derived(commandsOf(deviceById(devices, form.deviceId) ?? devices[0]));

  /** The draft with the stage on screen as the form says. */
  function stashed(): RemoteKeyBinding {
    const built = buildAction(form, { bluetooth, devices, existing: stageTarget(draft, stage) });
    return withStage(draft, stage, built, form, screenless);
  }

  function selectStage(id: string): void {
    draft = stashed();
    stage = id as StageKey;
    form = formFor(draft, stage, devices, activities);
  }

  const firstCommand = (deviceId: string) =>
    commandsOf(deviceById(devices, deviceId))[0]?.name ?? '';
</script>

{#snippet commandOf(label: string, which: 'On' | 'Off')}
  <label class="field">
    <span>{label}</span>
    <select
      bind:value={form[`layer${which}Device`]}
      onchange={() => (form[`layer${which}Command`] = firstCommand(form[`layer${which}Device`]))}
    >
      <option value="">{t('remotes.action_none')}</option>
      {#each devices as device (device.id)}
        <option value={String(device.id)}>{device.name}</option>
      {/each}
    </select>
  </label>
  {#if form[`layer${which}Device`]}
    <select aria-label={label} bind:value={form[`layer${which}Command`]}>
      {#each commandsOf(deviceById(devices, form[`layer${which}Device`])) as c (c.id ?? c.name)}
        <option value={c.name}>{c.name}</option>
      {/each}
    </select>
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

    <label class="field">
      <span>{t('remotes.action_type')}</span>
      <select bind:value={form.action}>
        <option value="none">{t('remotes.action_none')}</option>
        <option value="command">{t('remotes.action_command')}</option>
        {#if scope !== 'device'}
          <option value="activity_start">{t('remotes.action_activity_start')}</option>
          <option value="activity_stop">{t('remotes.action_activity_stop')}</option>
          {#if !bluetooth && !screenItem}
            <option value="help">{t('remotes.action_help')}</option>
            <option value="sleep_timer">{t('remotes.action_sleep_timer')}</option>
            <option value="layer_toggle">{t('remotes.action_layer_toggle')}</option>
          {/if}
        {/if}
        {#if form.action === 'script'}
          <option value="script">Script</option>
        {/if}
      </select>
    </label>

    {#if form.action === 'command'}
      <label class="field">
        <span>{t('remotes.target_device')}</span>
        <select
          bind:value={form.deviceId}
          onchange={() => (form.command = firstCommand(form.deviceId))}
        >
          {#each devices as device (device.id)}
            <option value={String(device.id)}>{device.name}</option>
          {/each}
        </select>
      </label>
      <label class="field">
        <span>{t('remotes.target_command')}</span>
        <select bind:value={form.command}>
          {#each commands as c (c.id ?? `${c.transport ?? ''}:${c.name}`)}
            <option value={c.name}>
              {c.transport ? `${c.name} [${c.transport.toUpperCase()}]` : c.name}
            </option>
          {/each}
        </select>
      </label>
    {:else if form.action === 'activity_start'}
      <label class="field">
        <span>{t('remotes.target_activity')}</span>
        <select bind:value={form.activityId}>
          {#each startable as activity (activity.id)}
            <option value={String(activity.id)}>{activity.name}</option>
          {/each}
        </select>
      </label>
    {:else if form.action === 'sleep_timer'}
      <TextField
        type="number"
        label={t('remotes.sleep_minutes')}
        min={0}
        max={240}
        bind:value={form.sleepMinutes}
      />
    {:else if form.action === 'layer_toggle'}
      <label class="field">
        <span>{t('remotes.target_layer')}</span>
        <select bind:value={form.layer}>
          <option value="">{t('remotes.default_layer_opt')}</option>
          {#each layerNames as name (name)}
            <option value={name}>{name}</option>
          {/each}
        </select>
      </label>
      {@render commandOf(t('remotes.layer_on_cmd'), 'On')}
      {@render commandOf(t('remotes.layer_off_cmd'), 'Off')}
    {/if}

    {#if stage === 'short' && !screenless && !screenItem}
      <SwitchRow label={t('remotes.confirm_press')} bind:checked={form.confirm} />
    {/if}

    {#if stage !== 'short'}
      <div class="timings">
        <TextField
          type="number"
          label={t('remotes.long_press_ms')}
          min={LONG_PRESS_MS.min}
          max={LONG_PRESS_MS.max}
          step={50}
          bind:value={form.longMs}
        />
        <TextField
          type="number"
          label={t('remotes.double_press_ms')}
          min={DOUBLE_PRESS_MS.min}
          max={DOUBLE_PRESS_MS.max}
          step={20}
          bind:value={form.doubleMs}
        />
      </div>
    {/if}

    <div class="footer">
      <Button variant="outlined" onclick={onclose}>{t('actions.cancel')}</Button>
      <Button onclick={() => onapply(stashed())}>{t('actions.save')}</Button>
    </div>
  </div>
</Sheet>

<style>
  .stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .timings {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(180px, 1fr));
    gap: var(--space-3);
  }

  .footer {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
  }

  .field {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    color: var(--text-variant);
    font-size: var(--size-label);
  }

  select {
    min-height: 40px;
    padding: 0 var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-sm);
    background: var(--surface);
    color: var(--text);
    font: inherit;
  }
</style>
