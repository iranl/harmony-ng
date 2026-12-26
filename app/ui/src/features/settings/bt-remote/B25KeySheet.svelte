<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import HaValueField from '../../devices/HaValueField.svelte';
  import { boundText, haValueSpec, replacedBySlider } from '../../devices/ha-value';
  import { commandOf } from '../../../lib/services/devices';
  import type { Activity, BtKeyBinding, Device } from '../../../lib/services/types';
  import { keptValue, NOTHING } from '../remotes/button-map';
  import {
    bindingActivity,
    bindingDevice,
    bindingKind,
    boundCommand,
    keyBinding,
    sentCommand,
    type BindingKind,
  } from './b25-map';

  /**
   * What one key does in one context (docs/UI_INVENTORY.md 10.05): nothing, a device's command,
   * starting an activity, turning off or turning a key layer over. Apply changes the editor's map
   * only; Save writes it.
   */
  interface Props {
    /** The key's name; the sheet is closed without one. */
    keyName: string | null;
    /** The context, as the sheet names it. */
    context: string;
    /** The context is a key layer: a key it leaves out is the running activity's. */
    inLayer: boolean;
    /** The named layers a key can turn over. */
    layerNames: readonly string[];
    binding: BtKeyBinding | undefined;
    devices: readonly Device[];
    activities: readonly Activity[];
    /** `null` leaves the key unmapped in this context. */
    onapply: (binding: BtKeyBinding | null) => void;
    onclose: () => void;
  }

  let {
    keyName,
    context,
    inLayer,
    layerNames,
    binding,
    devices,
    activities,
    onapply,
    onclose,
  }: Props = $props();

  /** A device's command as the fields choose it, and the one they opened with. */
  interface Choice {
    deviceId: string;
    /** The command's index in the device's list: a combined device can repeat a name (3.10). */
    command: string;
    /** The fixed value of a Home Assistant slider or select (docs/API.md 12.4), as the field shows it. */
    value: string;
    prev?: BtKeyBinding;
  }

  let kind = $state<BindingKind>('unmapped');
  /** What the key sends, and what a layer toggle sends as it turns the layer on and off. */
  let sends = $state<Choice>({ deviceId: '', command: '', value: '' });
  let on = $state<Choice>({ deviceId: '', command: '', value: '' });
  let off = $state<Choice>({ deviceId: '', command: '', value: '' });
  let activityId = $state('');
  let layer = $state('');
  let tried = $state(false);

  const deviceOf = (choice: Choice) => devices.find((each) => each.id === choice.deviceId);

  /** What value the chosen command takes: none for most commands. */
  const valueSpecOf = (device: Device | undefined, command: string) =>
    haValueSpec(
      device,
      device && command ? commandOf(device.commands[Number(command)]) : null,
      devices,
    );

  /** The value field, as the key sheet's edit of a command (keyBinding, sentCommand). */
  const edited = (choice: Choice) => ({ text: choice.value, devices });

  function choiceOf(prev: BtKeyBinding | undefined): Choice {
    const deviceId = bindingDevice(prev) ?? '';
    const device = devices.find((each) => each.id === deviceId);
    const index = device && prev ? boundCommand(device, prev) : -1;
    const command = index >= 0 ? String(index) : '';
    const value = command ? boundText(valueSpecOf(device, command), prev) : '';
    return { deviceId, command, value, prev };
  }

  // Each opening starts from the key's binding; a device list read meanwhile changes nothing.
  $effect(() => {
    if (keyName === null) return;
    const current = binding;
    untrack(() => {
      kind = bindingKind(current);
      sends = choiceOf(current);
      on = choiceOf(current?.on);
      off = choiceOf(current?.off);
      activityId = bindingActivity(current) ?? '';
      layer = current?.layer ?? '';
      tried = false;
    });
  });

  /** A reference the Hub no longer has stays visible, so that it is not lost unnoticed. */
  const missing = (id: string, known: boolean): SelectOption[] =>
    id && !known ? [{ value: id, label: t('b25.missing', { id }) }] : [];

  const kindOptions = $derived([
    { value: 'unmapped', label: t(inLayer ? 'b25.action_from_activity' : 'b25.action_unmapped') },
    // In a layer, nothing keeps the activity's binding from a key.
    ...(inLayer || bindingKind(binding) === 'none'
      ? [{ value: 'none', label: t('b25.action_nothing') }]
      : []),
    { value: 'device_cmd', label: t('b25.action_device_cmd') },
    { value: 'activity_start', label: t('b25.action_activity_start') },
    { value: 'activity_stop', label: t('b25.action_activity_stop') },
    { value: 'layer_toggle', label: t('remotes.action_layer_toggle') },
    ...(bindingKind(binding) === 'other'
      ? [
          {
            value: 'other',
            label: t('b25.action_keep', { action: String(binding?.action ?? binding?.type) }),
          },
        ]
      : []),
  ]);

  const deviceOptions = (choice: Choice, none: string): SelectOption[] => [
    { value: '', label: none },
    ...missing(choice.deviceId, Boolean(deviceOf(choice))),
    ...devices.map((each) => ({ value: each.id, label: each.name })),
  ];

  function commandOptions(device: Device, chosen: string): SelectOption[] {
    const commands = device.commands.map(commandOf);
    const names = commands.map((each) => each.name.toLowerCase());
    return [
      { value: '', label: t('b25.choose') },
      ...commands
        .map((each, index) => ({
          value: String(index),
          // Two commands of one name differ by transport (docs/API.md 3.10).
          label:
            names.indexOf(each.name.toLowerCase()) !== names.lastIndexOf(each.name.toLowerCase()) &&
            typeof each.transport === 'string'
              ? `${each.name} (${each.plugin ?? each.transport})`
              : each.name,
        }))
        .filter(
          ({ value }) => value === chosen || !replacedBySlider(device, commands[Number(value)]!),
        ),
    ];
  }

  const layerOptions = $derived([
    { value: '', label: t('b25.layer_activity') },
    ...missing(layer, layerNames.includes(layer)),
    ...layerNames.map((name) => ({ value: name, label: name })),
  ]);

  const activityOptions = $derived([
    { value: '', label: t('b25.choose') },
    ...missing(
      activityId,
      activities.some((each) => each.id === activityId),
    ),
    ...activities.map((each) => ({ value: each.id, label: each.name })),
  ]);

  const activityError = $derived(
    tried && kind === 'activity_start' && !activityId ? t('b25.pick_activity') : undefined,
  );

  /** What a toggle sends as `choice`: none, or null while its command is not chosen. */
  function toggleSends(choice: Choice, name: 'on' | 'off'): BtKeyBinding | null {
    if (!choice.deviceId) return {};
    const device = deviceOf(choice);
    // A deleted device's command stays as it was stored.
    if (!device) return choice.prev ? { [name]: choice.prev } : {};
    return choice.command
      ? { [name]: sentCommand(device, Number(choice.command), choice.prev, edited(choice)) }
      : null;
  }

  function apply(event: SubmitEvent): void {
    event.preventDefault();
    tried = true;
    switch (kind) {
      case 'unmapped':
        return onapply(null);
      case 'none':
        return onapply({ ...NOTHING });
      case 'device_cmd': {
        // the key's binding it replaces: the same command keeps its fixed value (12.4)
        const device = deviceOf(sends);
        if (device && sends.command)
          onapply(keyBinding(device, Number(sends.command), binding, edited(sends)));
        return;
      }
      case 'activity_start':
        if (activityId) onapply({ action: 'activity_start', activityId });
        return;
      case 'activity_stop':
        return onapply({ action: 'activity_stop' });
      case 'layer_toggle': {
        const turnedOn = toggleSends(on, 'on');
        const turnedOff = toggleSends(off, 'off');
        if (turnedOn && turnedOff)
          onapply({ action: 'layer_toggle', ...(layer && { layer }), ...turnedOn, ...turnedOff });
        return;
      }
      case 'other':
        return onclose();
    }
  }
</script>

{#snippet commandFields(choice: Choice, label: string, none: string, required: boolean)}
  {@const device = deviceOf(choice)}
  <SelectField
    {label}
    options={deviceOptions(choice, none)}
    bind:value={choice.deviceId}
    error={tried && required && !device ? t('b25.pick_device') : undefined}
    onchange={() => {
      choice.command = '';
      choice.value = '';
    }}
  />
  {#if device}
    <SelectField
      label={t('terms.command')}
      options={commandOptions(device, choice.command)}
      bind:value={choice.command}
      error={tried && !choice.command ? t('b25.pick_command') : undefined}
      hint={device.commands.length ? undefined : t('b25.no_commands')}
      onchange={() => (choice.value = '')}
    />
    <HaValueField
      spec={valueSpecOf(device, choice.command)}
      stored={choice.command
        ? keptValue(
            choice.prev,
            device.id,
            commandOf(device.commands[Number(choice.command)]!).name,
          )
        : null}
      bind:value={choice.value}
    />
  {/if}
{/snippet}

<Sheet
  open={keyName !== null}
  title={t('b25.sheet_title', { key: keyName ?? '' })}
  closeLabel={t('actions.close')}
  {onclose}
>
  <!-- The app checks the fields, as FormSheet does: a value out of range is saved as none (12.4). -->
  <form class="form" onsubmit={apply} novalidate>
    <p class="context">{context}</p>
    <SelectField
      label={t('b25.action')}
      options={kindOptions}
      value={kind}
      onchange={(value) => (kind = value as BindingKind)}
    />
    {#if kind === 'device_cmd'}
      {@render commandFields(sends, t('terms.device'), t('b25.choose'), true)}
    {:else if kind === 'activity_start'}
      <SelectField
        label={t('b25.activity_to_start')}
        options={activityOptions}
        bind:value={activityId}
        error={activityError}
      />
    {:else if kind === 'layer_toggle'}
      <SelectField label={t('remotes.target_layer')} options={layerOptions} bind:value={layer} />
      {@render commandFields(on, t('remotes.layer_on_cmd'), t('b25.action_nothing'), false)}
      {@render commandFields(off, t('remotes.layer_off_cmd'), t('b25.action_nothing'), false)}
    {/if}
    <div class="actions">
      <Button variant="text" onclick={() => onapply(null)}>{t('b25.clear_key')}</Button>
      <Button type="submit">{t('b25.apply')}</Button>
    </div>
  </form>
</Sheet>

<style>
  .form {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .context {
    margin: 0;
    color: var(--text-variant);
  }

  .actions {
    display: flex;
    justify-content: space-between;
    gap: var(--space-2);
  }
</style>
