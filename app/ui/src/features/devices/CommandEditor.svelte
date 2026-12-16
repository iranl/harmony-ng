<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import FormSheet from '../../lib/components/FormSheet.svelte';
  import RadioGroup from '../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import Stepper from '../../lib/components/Stepper.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import { deleteCommand, saveCommand } from '../../lib/services/commands';
  import { sendDeviceCommand, sendIrCode } from '../../lib/services/devices';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { Device, DeviceCommand } from '../../lib/services/types';
  import { getRouter, guardUnsavedChanges } from '../../lib/router/router.svelte';
  import { errorMessage } from '../../lib/util/errors';
  import { cleanCode } from './command-codes';
  import {
    codeProblem,
    testProblem,
    COMMAND_PORTS,
    COMMAND_REPEATS,
    commandFields,
    commandForm,
    editsCode,
    formChanged,
    missingPlugin,
    pluginToSend,
    testPress,
    type CodeTransport,
    type CommandForm,
  } from './command-form';
  import {
    commandTransport,
    holdClassOptions,
    irAlternative,
    isLockedCommand,
    nameKey,
    nameTaken,
    sendsByCode,
  } from './devices';

  /**
   * A command of the device (docs/API.md 3.5), for administrators: its name, its code and, for
   * infrared, its repeats and port, how a held key repeats it; a test, a save and a delete. The
   * sheet is open while `command` is set. Sequences have their own editor.
   */
  interface Props {
    device: Device;
    command: DeviceCommand | null;
    onclose: () => void;
    http?: Pick<HubHttpClient, 'post'>;
    inventory?: Pick<InventoryStore, 'load'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    device,
    command,
    onclose,
    http = appHubHttp,
    inventory = appInventory(),
    snackbar = appSnackbar(),
  }: Props = $props();

  const CODE_LABELS: Readonly<Record<CodeTransport, MessageKey>> = {
    ir: 'commands.code_ir',
    bluetooth: 'commands.code_bluetooth',
    plugin: 'commands.code_plugin',
  };

  const transport = $derived(command ? commandTransport(device, command) : 'ir');
  const locked = $derived(command !== null && isLockedCommand(device, command));
  const irAlt = $derived(command && irAlternative(device, command));
  const portOptions = $derived(
    COMMAND_PORTS.map((port) => ({
      value: String(port),
      // 0 is the device's own port here, where the device's settings call it none.
      label: port === 0 ? t('commands.port_0') : t(`device_settings.port_${port}`),
    })),
  );
  const protocolOptions = $derived([
    { value: 'raw', label: t('commands.protocol_raw') },
    { value: 'keycode', label: t('commands.protocol_keycode') },
  ]);

  let form = $state<CommandForm>(commandForm({ name: '' }));
  // The command as it opened: what the user did not change is saved as the Hub holds it.
  let opened = $state.raw<CommandForm>(commandForm({ name: '' }));
  // Once a save was refused, what is still wrong shows, and goes as it is put right; a test after
  // it checks the code it sends, even unchanged, and leaves the name's problem shown.
  let saveChecked = $state(false);
  const plugin = $derived(command && pluginToSend(device, command, transport, form, opened));
  let checking = $state<'save' | 'test' | null>(null);
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!saveChecked || !command) return null;
    // A name of `<`, `>` or control characters only is none: the Hub would drop the command.
    if (nameKey(form.name) === '') return 'commands.name_required';
    // The name is checked in the slot the command is saved to: its new code may name a plugin.
    const saved = plugin ? { ...command, plugin } : command;
    return nameTaken(device, saved, form.name) ? 'commands.name_taken' : null;
  });
  const codeIssue = $derived.by(() => {
    if (checking === 'test') return testProblem(transport, form, sendsByCode(device));
    if (checking !== 'save') return null;
    return (
      codeProblem(transport, form, opened, sendsByCode(device)) ??
      missingPlugin(device, transport, form, opened)
    );
  });
  // Commands go to the remotes with a push: one held here would be left out of it. A save in
  // flight still counts, until the sheet closes.
  const router = getRouter();
  guardUnsavedChanges(() => command !== null && formChanged(form, opened), { holdsPush: true });
  let error = $state('');
  let tested = $state('');
  let busy = $state(false);
  let confirming = $state(false);
  // Each opening counts: an answer to an earlier one (a save of the previous command) is dropped.
  let opening = 0;

  $effect.pre(() => {
    const next = command;
    untrack(() => {
      opening += 1;
      if (next) {
        form = commandForm(next);
        opened = commandForm(next);
      }
      error = tested = '';
      busy = confirming = saveChecked = false;
      checking = null;
    });
  });

  const codeHint = $derived.by(() => {
    if (transport === 'ir') return t(`commands.code_hint_${form.protocol}`);
    return t(transport === 'plugin' ? 'commands.code_hint_plugin' : 'commands.code_hint_bluetooth');
  });

  /** Runs one request for this opening; what it leaves on screen is dropped if the sheet moved on. */
  async function run(work: () => Promise<string | void>): Promise<void> {
    const mine = opening;
    busy = true;
    error = tested = '';
    try {
      const done = await work();
      if (mine === opening && done) tested = done;
    } catch (failure) {
      if (mine === opening) error = errorMessage(failure);
    } finally {
      if (mine === opening) busy = false;
    }
  }

  function save(saved: DeviceCommand): void {
    checking = 'save';
    saveChecked = true;
    if (nameProblem || codeIssue) return;
    const fields = { ...commandFields(transport, form, opened), ...(plugin && { plugin }) };
    void run(async () => {
      await saveCommand(http, device.id, fields, saved);
      // Leaving was asked for while the save ran: nothing is unsaved any more.
      if (router.leavePending) router.confirmLeave();
      onclose();
      snackbar.show(t('commands.saved'));
      void inventory.load();
    });
  }

  /**
   * An infrared code goes out as typed, before it is saved; another kind of command has no route
   * for a code alone, so its saved version goes out.
   */
  function test(saved: DeviceCommand): void {
    if (transport !== 'ir') {
      void run(async () => {
        await sendDeviceCommand(http, device.id, saved);
        return t('devices.sent', { command: saved.name, device: device.name });
      });
      return;
    }
    checking = 'test';
    if (codeIssue) return;
    void run(async () => {
      await sendIrCode(http, cleanCode(form.code), testPress(device, form));
      return t('commands.code_sent');
    });
  }

  /** A plugin command's infrared alternative goes out as an infrared command of the device would. */
  function testIrAlternative(code: string): void {
    void run(async () => {
      await sendIrCode(http, code, testPress(device, form));
      return t('commands.code_sent');
    });
  }

  function remove(saved: DeviceCommand): void {
    confirming = false;
    void run(async () => {
      await deleteCommand(http, device.id, saved);
      onclose();
      snackbar.show(t('commands.deleted'));
      void inventory.load();
    });
  }
</script>

<FormSheet
  open={command !== null}
  title={t('devices.edit_command', { command: command?.name ?? '' })}
  closeLabel={t('actions.close')}
  submitLabel={t('actions.save')}
  {busy}
  {error}
  onsubmit={() => command && save(command)}
  {onclose}
>
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    readonly={locked}
    bind:value={form.name}
    autocomplete="off"
  />
  {#if transport === 'ir'}
    <div>
      <SectionLabel label={t('commands.protocol_label')} level={3} />
      <RadioGroup
        label={t('commands.protocol_label')}
        options={protocolOptions}
        bind:value={form.protocol}
      />
    </div>
  {/if}
  {#if editsCode(transport)}
    <TextField
      label={t(CODE_LABELS[transport])}
      hint={codeHint}
      error={codeIssue ? t(codeIssue) : undefined}
      readonly={locked}
      rows={transport === 'ir' ? 4 : 2}
      code
      bind:value={form.code}
    />
  {/if}
  {#if transport === 'ir'}
    <Stepper
      label={t('commands.repeats_label')}
      decrementLabel={t('commands.repeats_less')}
      incrementLabel={t('commands.repeats_more')}
      hint={t('commands.repeats_hint')}
      min={COMMAND_REPEATS.min}
      max={COMMAND_REPEATS.max}
      bind:value={form.repeats}
    />
    <SelectField
      label={t('commands.port_label')}
      options={portOptions}
      value={String(form.port)}
      onchange={(value) => (form.port = Number(value))}
    />
  {/if}
  {#if transport !== 'ha'}
    <div>
      <SectionLabel label={t('commands.hold_class_label')} level={3} />
      <RadioGroup
        label={t('commands.hold_class_label')}
        options={holdClassOptions()}
        bind:value={form.commandClass}
      />
    </div>
  {/if}
  {#if irAlt}
    <p class="note">{t('commands.ir_alt_note', { code: irAlt.code, field: irAlt.field })}</p>
  {/if}
  {#if locked}
    <p class="note">{t('commands.locked_hint')}</p>
  {:else if transport !== 'ir'}
    <p class="note">{t('commands.test_saved_hint')}</p>
  {/if}
  {#if tested}<p class="note" role="status">{tested}</p>{/if}

  {#snippet actions()}
    {#if command}
      {@const saved = command}
      {#if !locked}
        <Button variant="text" disabled={busy} onclick={() => (confirming = true)}>
          {t('actions.delete')}
        </Button>
      {/if}
      {#if irAlt}
        {@const code = irAlt.code}
        <Button variant="outlined" disabled={busy} onclick={() => testIrAlternative(code)}>
          {t('commands.test_ir_alt')}
        </Button>
      {/if}
      <Button variant="outlined" disabled={busy} onclick={() => test(saved)}>
        {t('commands.test')}
      </Button>
    {/if}
  {/snippet}
</FormSheet>

<!-- Beside the sheet, not inside it: the dialog traps the focus over the sheet's own trap. -->
<Dialog
  open={confirming}
  destructive
  title={t('commands.delete_title', { command: command?.name ?? '' })}
  message={t('commands.delete_message')}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => command && remove(command)}
  oncancel={() => (confirming = false)}
/>

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
