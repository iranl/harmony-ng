<script lang="ts">
  import { untrack } from 'svelte';
  import FormSheet from '../../lib/components/FormSheet.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { commandOf } from '../../lib/services/devices';
  import type { LayoutButton } from '../../lib/services/remote-layouts';
  import type { Device } from '../../lib/services/types';
  import { commandChoices, deviceOptions } from '../settings/remotes/command-options';
  import { holdRepeats } from './keys';
  import {
    BUTTON_VARIANTS,
    formCommand,
    layoutButtonForm,
    layoutButtonFromForm,
  } from './layout-edit';

  /**
   * One on-screen button of the remote (docs/UI_INVENTORY.md 3.08 to 3.10): the device and the
   * command it sends, its label, its style and whether a held press repeats. A key of the keypad
   * (`keyLabel`) has its device and command only.
   */
  interface Props {
    /** The button as stored; null for a new one. */
    button: LayoutButton | null;
    /** The scope's own devices, offered first. */
    devices: readonly Device[];
    /** Every device of the Hub: a button may send to one outside the scope. */
    inventory: readonly Device[];
    /** Whether More keys shows a button: not one that sends a key the keypad has. */
    shown?: (button: LayoutButton) => boolean;
    /**
     * The key of the keypad being changed, by its name: only its device and command are edited,
     * its caption and style stay for the legacy remotes.
     */
    keyLabel?: string;
    onsave: (button: LayoutButton) => void;
    onclose: () => void;
  }

  let {
    button,
    devices,
    inventory,
    shown = () => true,
    keyLabel,
    onsave,
    onclose,
  }: Props = $props();

  // The editor mounts the sheet for one button: it starts from that button.
  let form = $state(
    untrack(() => layoutButtonForm(button, inventory, String(devices[0]?.id ?? ''))),
  );
  let missing = $state(false);

  const others = $derived(
    inventory.filter(({ id }) => !devices.some((device) => device.id === id)),
  );
  const deviceChoices = $derived([
    { label: t('remote_edit.scope_devices'), options: deviceOptions(devices) },
    ...(others.length > 0
      ? [{ label: t('remote_edit.other_devices'), options: deviceOptions(others) }]
      : []),
  ]);
  const commandsOf = (id: string) =>
    inventory.find((device) => device.id === id)?.commands.map(commandOf) ?? [];
  const commands = $derived(commandsOf(form.deviceId));
  const command = $derived(formCommand(form, inventory));
  const built = $derived(layoutButtonFromForm(form, button, inventory));
  const VARIANT_LABELS: Record<(typeof BUTTON_VARIANTS)[number], MessageKey> = {
    '': 'remote_edit.variant_dark',
    primary: 'remote_edit.variant_primary',
    accent: 'remote_edit.variant_accent',
    warning: 'remote_edit.variant_warning',
    danger: 'remote_edit.variant_danger',
  };

  function submit(): void {
    missing = built === null;
    if (built) onsave(built);
  }
</script>

<FormSheet
  open
  title={keyLabel !== undefined
    ? t('remote_edit.key_title', { key: keyLabel })
    : t(button ? 'remote_edit.edit_title' : 'remote_edit.new_title')}
  closeLabel={t('actions.close')}
  submitLabel={t('actions.save')}
  error={missing ? t('remote_edit.no_command') : null}
  onsubmit={submit}
  {onclose}
>
  <SelectField
    label={t('remotes.target_device')}
    bind:value={form.deviceId}
    options={deviceChoices}
    onchange={(id) => (form.commandIndex = commandsOf(id).length > 0 ? '0' : '')}
  />
  <SelectField
    label={t('remotes.target_command')}
    bind:value={form.commandIndex}
    options={commandChoices(commands)}
    hint={built && !shown(built) ? t('remote_edit.on_keypad') : undefined}
  />
  {#if keyLabel === undefined}
    <TextField
      label={t('screen_buttons.label')}
      placeholder={command?.name ?? ''}
      autocomplete="off"
      bind:value={form.label}
    />
    <SelectField
      label={t('remote_edit.variant')}
      bind:value={form.variant}
      options={BUTTON_VARIANTS.map((value) => ({ value, label: t(VARIANT_LABELS[value]) }))}
    />
    <SelectField
      label={t('remote_edit.hold_repeat')}
      bind:value={form.holdRepeat}
      options={[
        {
          value: 'auto',
          label: t(
            command && holdRepeats(command, form.label)
              ? 'remote_edit.hold_auto_repeat'
              : 'remote_edit.hold_auto_single',
          ),
        },
        { value: 'on', label: t('remote_edit.hold_on') },
        { value: 'off', label: t('remote_edit.hold_off') },
      ]}
    />
  {/if}
</FormSheet>
