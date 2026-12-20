<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import HaValueField from '../../devices/HaValueField.svelte';
  import { haValueSpec, valueText } from '../../devices/ha-value';
  import { commandOf } from '../../../lib/services/devices';
  import type { Activity, BtKeyBinding, Device } from '../../../lib/services/types';
  import {
    bindingActivity,
    bindingDevice,
    bindingKind,
    boundCommand,
    keyBinding,
    type BindingKind,
  } from './b25-map';

  /**
   * What one key does in one context (docs/UI_INVENTORY.md 10.05): nothing, a device's command,
   * starting an activity or turning off. Apply changes the editor's map only; Save writes it.
   */
  interface Props {
    /** The key's name; the sheet is closed without one. */
    keyName: string | null;
    contextName: string;
    binding: BtKeyBinding | undefined;
    devices: readonly Device[];
    activities: readonly Activity[];
    /** `null` leaves the key unmapped in this context. */
    onapply: (binding: BtKeyBinding | null) => void;
    onclose: () => void;
  }

  let { keyName, contextName, binding, devices, activities, onapply, onclose }: Props = $props();

  let kind = $state<BindingKind>('unmapped');
  let deviceId = $state('');
  /** The command's index in the device's list: a combined device can repeat a name (3.10). */
  let command = $state('');
  let activityId = $state('');
  /** The fixed value of a Home Assistant slider or select (docs/API.md 12.4), as the field shows it. */
  let value = $state('');
  let tried = $state(false);

  // Each opening starts from the key's binding; a device list read meanwhile changes nothing.
  $effect(() => {
    if (keyName === null) return;
    const current = binding;
    untrack(() => {
      kind = bindingKind(current);
      deviceId = bindingDevice(current) ?? '';
      activityId = bindingActivity(current) ?? '';
      const bound = devices.find((each) => each.id === deviceId);
      const index = bound && current ? boundCommand(bound, current) : -1;
      command = index >= 0 ? String(index) : '';
      value =
        bound && index >= 0
          ? valueText(haValueSpec(bound, commandOf(bound.commands[index]), devices), current?.value)
          : '';
      tried = false;
    });
  });

  const device = $derived(devices.find((each) => each.id === deviceId));
  const commands = $derived((device?.commands ?? []).map(commandOf));
  const valueSpec = $derived(
    haValueSpec(device, command ? commands[Number(command)] : null, devices),
  );

  /** A reference the Hub no longer has stays visible, so that it is not lost unnoticed. */
  const missing = (id: string, known: boolean): SelectOption[] =>
    id && !known ? [{ value: id, label: t('b25.missing', { id }) }] : [];

  const kindOptions = $derived([
    { value: 'unmapped', label: t('b25.action_unmapped') },
    { value: 'device_cmd', label: t('b25.action_device_cmd') },
    { value: 'activity_start', label: t('b25.action_activity_start') },
    { value: 'activity_stop', label: t('b25.action_activity_stop') },
    ...(bindingKind(binding) === 'other'
      ? [
          {
            value: 'other',
            label: t('b25.action_keep', { action: String(binding?.action ?? binding?.type) }),
          },
        ]
      : []),
  ]);

  const deviceOptions = $derived([
    { value: '', label: t('b25.choose') },
    ...missing(deviceId, Boolean(device)),
    ...devices.map((each) => ({ value: each.id, label: each.name })),
  ]);

  const commandOptions = $derived.by(() => {
    const names = commands.map((each) => each.name.toLowerCase());
    return [
      { value: '', label: t('b25.choose') },
      ...commands.map((each, index) => ({
        value: String(index),
        // Two commands of one name differ by transport (docs/API.md 3.10).
        label:
          names.indexOf(each.name.toLowerCase()) !== names.lastIndexOf(each.name.toLowerCase()) &&
          typeof each.transport === 'string'
            ? `${each.name} (${each.plugin ?? each.transport})`
            : each.name,
      })),
    ];
  });

  const activityOptions = $derived([
    { value: '', label: t('b25.choose') },
    ...missing(
      activityId,
      activities.some((each) => each.id === activityId),
    ),
    ...activities.map((each) => ({ value: each.id, label: each.name })),
  ]);

  const deviceError = $derived(
    tried && kind === 'device_cmd' && !device ? t('b25.pick_device') : undefined,
  );
  const commandError = $derived(
    tried && kind === 'device_cmd' && device && !command ? t('b25.pick_command') : undefined,
  );
  const activityError = $derived(
    tried && kind === 'activity_start' && !activityId ? t('b25.pick_activity') : undefined,
  );

  function apply(event: SubmitEvent): void {
    event.preventDefault();
    tried = true;
    switch (kind) {
      case 'unmapped':
        return onapply(null);
      case 'device_cmd':
        // the key's binding it replaces: the same command keeps its fixed value (12.4)
        if (device && command)
          onapply(keyBinding(device, Number(command), binding, { text: value, devices }));
        return;
      case 'activity_start':
        if (activityId) onapply({ action: 'activity_start', activityId });
        return;
      case 'activity_stop':
        return onapply({ action: 'activity_stop' });
      case 'other':
        return onclose();
    }
  }
</script>

<Sheet
  open={keyName !== null}
  title={t('b25.sheet_title', { key: keyName ?? '' })}
  closeLabel={t('actions.close')}
  {onclose}
>
  <!-- The app checks the fields, as FormSheet does: a value out of range is saved as none (12.4). -->
  <form class="form" onsubmit={apply} novalidate>
    <p class="context">{t('b25.sheet_context', { activity: contextName })}</p>
    <SelectField
      label={t('b25.action')}
      options={kindOptions}
      value={kind}
      onchange={(value) => (kind = value as BindingKind)}
    />
    {#if kind === 'device_cmd'}
      <SelectField
        label={t('terms.device')}
        options={deviceOptions}
        bind:value={deviceId}
        error={deviceError}
        onchange={() => {
          command = '';
          value = '';
        }}
      />
      {#if device}
        <SelectField
          label={t('terms.command')}
          options={commandOptions}
          bind:value={command}
          error={commandError}
          hint={commands.length ? undefined : t('b25.no_commands')}
          onchange={() => (value = '')}
        />
        <HaValueField spec={valueSpec} bind:value />
      {/if}
    {:else if kind === 'activity_start'}
      <SelectField
        label={t('b25.activity_to_start')}
        options={activityOptions}
        bind:value={activityId}
        error={activityError}
      />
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
