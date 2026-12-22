<script lang="ts">
  import { untrack } from 'svelte';
  import FormSheet from '../../lib/components/FormSheet.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { commandOf } from '../../lib/services/devices';
  import type { LayoutButton } from '../../lib/services/remote-layouts';
  import type { Device } from '../../lib/services/types';
  import HaValueField from '../devices/HaValueField.svelte';
  import { haValueSpec } from '../devices/ha-value';
  import { commandChoices, deviceOptions } from '../settings/remotes/command-options';
  import { holdRepeats, isRoleCommand, roleLabel, type KeyRole } from './keys';
  import {
    BUTTON_VARIANTS,
    formCommand,
    layoutButtonForm,
    layoutButtonFromForm,
  } from './layout-edit';

  /**
   * One on-screen button of the remote (docs/UI_INVENTORY.md 3.08 to 3.10): the device and the
   * command it sends, its label, its style and whether a held press repeats. A key of the keypad
   * (`role`) has its device, its command and its label only.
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
     * The key of the keypad being changed: its style stays for the legacy remotes, and without a
     * label it shows its name and icon while it sends one of its own commands, else the command's
     * name (docs/UI_DESIGN.md 7.3).
     */
    role?: KeyRole;
    onsave: (button: LayoutButton) => void;
    onclose: () => void;
  }

  let { button, devices, inventory, shown = () => true, role, onsave, onclose }: Props = $props();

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
  /** What value the picked command takes (docs/API.md 12.4): none for most commands. */
  const valueSpec = $derived(
    haValueSpec(
      inventory.find((device) => device.id === form.deviceId),
      command,
      inventory,
    ),
  );
  /** What the button shows without a label of its own. */
  const caption = $derived(
    role !== undefined && (!command || isRoleCommand(role, command.name))
      ? roleLabel(role)
      : (command?.name ?? ''),
  );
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
  title={role !== undefined
    ? t('remote_edit.key_title', { key: roleLabel(role) })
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
    onchange={(id) => {
      form.commandIndex = commandsOf(id).length > 0 ? '0' : '';
      form.value = '';
    }}
  />
  <SelectField
    label={t('remotes.target_command')}
    bind:value={form.commandIndex}
    options={commandChoices(commands)}
    hint={built && !shown(built) ? t('remote_edit.on_keypad') : undefined}
    onchange={() => (form.value = '')}
  />
  <HaValueField spec={valueSpec} bind:value={form.value} />
  <TextField
    label={t('screen_buttons.label')}
    placeholder={caption}
    hint={role !== undefined ? t('remote_edit.key_label_hint') : undefined}
    autocomplete="off"
    bind:value={form.label}
  />
  {#if role === undefined}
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
