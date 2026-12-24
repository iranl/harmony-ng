<script lang="ts">
  import { tick, untrack } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import FormSheet from '../../lib/components/FormSheet.svelte';
  import IconPicker, { type IconPickerHttp } from '../../lib/components/IconPicker.svelte';
  import RadioGroup from '../../lib/components/RadioGroup.svelte';
  import { storedIconName } from '../../lib/icons/icon-name.svelte';
  import { deviceIconPaths } from '../../lib/icons/item-icons';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import IrPortsField from './IrPortsField.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import SelectField from '../../lib/components/SelectField.svelte';
  import Stepper from '../../lib/components/Stepper.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import BtModifierChips from './BtModifierChips.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import { btHostKeys, btHostState, sendBtKey, type BtHub } from '../../lib/services/bluetooth';
  import { deleteCommand, saveCommand } from '../../lib/services/commands';
  import { sendDeviceCommand, sendIrCode } from '../../lib/services/devices';
  import type { HubHttpClient } from '../../lib/services/http';
  import { repeatingPronto, sentOnce } from '../../lib/services/ir-codes';
  import { anyRemoteSendsIr } from './settings/device-form';
  import { getHub } from '../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { Device, DeviceCommand } from '../../lib/services/types';
  import { getRouter, guardUnsavedChanges } from '../../lib/router/router.svelte';
  import { errorMessage } from '../../lib/util/errors';
  import { deviceHost } from '../remote/bt-keys';
  import { HTTP_METHODS, problemText } from './add/net';
  import { cleanCode, irProtocol } from './command-codes';
  import {
    canDuplicate,
    codeProblem,
    testProblem,
    COMMAND_PORTS,
    COMMAND_REPEATS,
    commandFields,
    commandForm,
    duplicateFields,
    editsCode,
    formChanged,
    missingPlugin,
    netProblems,
    pluginToSend,
    testPress,
    type CodeTransport,
    type CommandForm,
  } from './command-form';
  import {
    commandNetTransport,
    commandTransport,
    holdClassOptions,
    irAlternative,
    isLockedCommand,
    nameKey,
    nameTaken,
    sendsByCode,
  } from './devices';
  import { effectiveHoldBehavior } from './hold-behavior';
  import {
    btScriptErrorMessage,
    btScriptOfCode,
    BtMacroRun,
    DEFAULT_GAP_MS,
    macroOutcomeMessage,
    parseBtScript,
  } from './tools/bt-macro.svelte';

  /**
   * A command of the device (docs/API.md 3.5), for administrators: its name, its code and, for
   * infrared, its repeats and port, how a held key repeats it; a test, a save and a delete, and
   * a new command made from it (Duplicate). The sheet is open while `command` is set. Sequences
   * have their own editor.
   */
  interface Props {
    device: Device;
    command: DeviceCommand | null;
    onclose: () => void;
    http?: Pick<HubHttpClient, 'post'>;
    inventory?: Pick<InventoryStore, 'load'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    /** The socket a typed Bluetooth code goes out on; the app's Hub when not given. */
    hub?: BtHub;
    /** The Hub's IR outputs (3, or 7 on a Hub Pro 2400); the app's Hub's when not given. */
    irOutputs?: number;
    /** Where the icon picker reads the Hub's icons; the app's client by default. */
    iconHttp?: IconPickerHttp;
  }

  let {
    device,
    command,
    onclose,
    http = appHubHttp,
    inventory = appInventory(),
    snackbar = appSnackbar(),
    hub,
    irOutputs,
    iconHttp,
  }: Props = $props();

  const outputs = $derived(irOutputs ?? getHub().snapshot?.hub.ir_outputs ?? 3);
  /** A paired screen remote sends IR itself: the "RF remote" output can be chosen. */
  const remoteIr = $derived(anyRemoteSendsIr(getHub().rfStatus?.slots));

  const CODE_LABELS: Readonly<Record<CodeTransport, MessageKey>> = {
    ir: 'commands.code_ir',
    bluetooth: 'commands.code_bluetooth',
    plugin: 'commands.code_plugin',
  };

  const transport = $derived(command ? commandTransport(device, command) : 'ir');
  const netTransport = $derived(command ? commandNetTransport(device, command) : null);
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
  // The form is a new command that started as a copy of `command`, which a save leaves as it is.
  let copying = $state(false);
  let nameField = $state<HTMLElement | null>(null);
  let codeField = $state<HTMLElement | null>(null);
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
    const saved = {
      ...command,
      ...(plugin && { plugin }),
      // A copy is no command of the device yet: the name of the one it came from is taken too.
      ...(copying && { id: undefined, name: '' }),
    };
    return nameTaken(device, saved, form.name) ? 'commands.name_taken' : null;
  });
  const codeIssue = $derived.by(() => {
    if (checking === 'test') return testProblem(transport, form, sendsByCode(device));
    if (checking !== 'save') return null;
    if (copying && editsCode(transport) && cleanCode(form.code) === '') {
      return 'commands.code_required';
    }
    return (
      codeProblem(transport, form, opened, sendsByCode(device)) ??
      missingPlugin(device, transport, form, opened)
    );
  });
  const netIssues = $derived(saveChecked ? netProblems(netTransport, form) : {});
  // Commands go to the remotes with a push: one held here would be left out of it. A save in
  // flight still counts, until the sheet closes.
  const router = getRouter();
  guardUnsavedChanges(() => command !== null && formChanged(form, opened), { holdsPush: true });
  let error = $state('');
  let tested = $state('');
  let busy = $state(false);
  let confirming = $state(false);
  let choosingIcon = $state(false);

  function keepEnter(node: HTMLElement) {
    const keep = (event: KeyboardEvent) => {
      const field = event.target;
      if (event.key !== 'Enter' || !(field instanceof HTMLInputElement)) return;
      if (['text', 'search', 'url'].includes(field.type)) event.preventDefault();
    };
    node.addEventListener('keydown', keep);
    return () => node.removeEventListener('keydown', keep);
  }
  // Each opening counts: an answer to an earlier one (a save of the previous command) is dropped.
  let opening = 0;
  // A typed script being tried: a new opening, or leaving the sheet, stops it.
  let scriptRun: BtMacroRun | null = null;
  $effect(() => () => scriptRun?.stop());

  $effect.pre(() => {
    const next = command;
    untrack(() => {
      opening += 1;
      scriptRun?.stop();
      if (next) {
        form = commandForm(next);
        opened = commandForm(next);
      }
      error = tested = '';
      busy = confirming = saveChecked = copying = false;
      checking = null;
    });
  });

  const codeHint = $derived.by(() => {
    if (transport === 'ir') return t(`commands.code_hint_${form.protocol}`);
    return t(transport === 'plugin' ? 'commands.code_hint_plugin' : 'commands.code_hint_bluetooth');
  });

  const irCode = $derived(transport === 'ir' ? cleanCode(form.code) : '');
  const once = $derived(irProtocol(irCode) !== undefined && sentOnce(irCode));
  const repeating = $derived(once ? repeatingPronto(irCode) : '');

  /** Lets the code repeat. The button goes away with it, so the focus moves to the code. */
  function letRepeat(): void {
    form.code = repeating;
    codeField?.querySelector('textarea')?.focus();
  }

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
    if (nameProblem || codeIssue || Object.keys(netProblems(netTransport, form)).length > 0) return;
    const fields = {
      ...(copying
        ? duplicateFields(device, saved, form)
        : commandFields(transport, form, opened, netTransport)),
      ...(plugin && { plugin }),
    };
    const replaced = copying ? undefined : saved;
    void run(async () => {
      await saveCommand(http, device.id, fields, replaced);
      // Leaving was asked for while the save ran: nothing is unsaved any more.
      if (router.leavePending) router.confirmLeave();
      onclose();
      snackbar.show(t('commands.saved'));
      void inventory.load();
    });
  }

  /**
   * Turns the form into a new command that starts as this one, with what was typed so far. The
   * button goes away with it, so the focus moves to the name, the first thing to change.
   */
  async function duplicate(source: DeviceCommand): Promise<void> {
    copying = true;
    form.name = t('activities.copy_name', { name: form.name.trim() || source.name });
    error = tested = '';
    saveChecked = false;
    checking = null;
    await tick();
    const input = nameField?.querySelector('input');
    input?.focus();
    input?.select();
  }

  /** The code of a Bluetooth command as typed, when it is not the saved one (issue #725). */
  function typedBluetoothCode(): string | undefined {
    if (transport !== 'bluetooth') return undefined;
    const code = cleanCode(form.code);
    return code === cleanCode(opened.code) ? undefined : code;
  }

  /**
   * Sends a typed Bluetooth code to the device's host, as the Custom Bluetooth panel's Test does: a
   * key straight to the host, a script a step at a time.
   */
  async function testBluetoothCode(code: string): Promise<string> {
    const bt = hub ?? getHub();
    const host = deviceHost(device);
    const script = btScriptOfCode(code);
    if (script !== undefined) {
      const steps = parseBtScript(script);
      if (!Array.isArray(steps)) throw new Error(btScriptErrorMessage(steps));
      scriptRun?.stop();
      const runner = (scriptRun = new BtMacroRun(bt));
      await runner.start(steps, DEFAULT_GAP_MS, host);
      const said = runner.outcome ? macroOutcomeMessage(runner.outcome, device.name) : '';
      if (runner.outcome?.kind === 'done' || runner.outcome?.kind === 'stopped') return said;
      throw new Error(said);
    }
    // The ack only says the key reached hub_btstack: the pushed status says whether the host has it.
    const state = btHostState(bt.btStatus, host);
    await sendBtKey(bt, code, 'tap', host);
    if (state === 'connected') return t('command_add.key_sent');
    return t(state === 'disconnected' ? 'command_add.key_host_off' : 'command_add.key_handed');
  }

  /**
   * An infrared code goes out as typed, before it is saved, and so does a changed Bluetooth code;
   * another command has no route for a code alone, so its saved version goes out.
   */
  function test(saved: DeviceCommand): void {
    const typed = typedBluetoothCode();
    if (transport !== 'ir' && typed === undefined) {
      void run(async () => {
        await sendDeviceCommand(http, device.id, saved);
        return t('devices.sent', { command: saved.name, device: device.name });
      });
      return;
    }
    checking = 'test';
    if (codeIssue) return;
    if (typed !== undefined) {
      void run(() => testBluetoothCode(typed));
      return;
    }
    void run(async () => {
      await sendIrCode(http, cleanCode(form.code), testPress(device, form, outputs));
      return t('commands.code_sent');
    });
  }

  /** A plugin command's infrared alternative goes out as an infrared command of the device would. */
  function testIrAlternative(code: string): void {
    void run(async () => {
      await sendIrCode(http, code, testPress(device, form, outputs));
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
  title={copying
    ? t('command_add.title')
    : t('devices.edit_command', { command: command?.name ?? '' })}
  closeLabel={t('actions.close')}
  submitLabel={t('actions.save')}
  {busy}
  {error}
  onsubmit={() => command && save(command)}
  {onclose}
>
  <div bind:this={nameField}>
    <TextField
      label={t('commands.name_label')}
      error={nameProblem ? t(nameProblem) : undefined}
      readonly={locked}
      bind:value={form.name}
      autocomplete="off"
    />
  </div>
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
    <div bind:this={codeField}>
      <TextField
        label={t(CODE_LABELS[transport])}
        hint={codeHint}
        error={codeIssue ? t(codeIssue) : undefined}
        readonly={locked}
        rows={transport === 'ir' ? 4 : 2}
        code
        bind:value={form.code}
      />
    </div>
    <!-- an infrared device sends Bluetooth by the code's HID: prefix, which a chord drops -->
    {#if transport === 'bluetooth' && !sendsByCode(device) && !locked && !form.code
        .trim()
        .startsWith('BT:SCRIPT:')}
      <BtModifierChips
        code={form.code}
        hostKeys={btHostKeys((hub ?? getHub()).btStatus, deviceHost(device))}
        onchange={(next) => (form.code = next)}
      />
    {/if}
  {/if}
  {#if netTransport === 'http'}
    <div class="net-row">
      <SelectField
        label={t('command_add.net_method')}
        options={HTTP_METHODS.map((method) => ({ value: method, label: method }))}
        bind:value={form.httpMethod}
      />
      <TextField
        label={t('command_add.net_path')}
        code
        placeholder="/"
        autocomplete="off"
        error={netIssues.path && problemText(netIssues.path)}
        bind:value={form.httpPath}
      />
    </div>
    <TextField
      label={t('command_add.net_body')}
      rows={3}
      code
      error={netIssues.body && problemText(netIssues.body)}
      bind:value={form.httpBody}
    />
    <TextField
      label={t('command_add.net_content_type')}
      code
      autocomplete="off"
      error={netIssues.contentType && problemText(netIssues.contentType)}
      bind:value={form.httpContentType}
    />
    <TextField
      label={t('command_add.net_command_headers')}
      rows={2}
      code
      hint={t('command_add.net_headers_hint')}
      error={netIssues.headers && problemText(netIssues.headers)}
      bind:value={form.httpHeaders}
    />
    <p class="note">
      {t('command_add.net_placeholders_hint', { device: '{device}', command: '{command}' })}
    </p>
  {:else if netTransport === 'tcp'}
    <div class="net-row">
      <TextField
        label={t('command_add.net_payload')}
        code
        autocomplete="off"
        hint={form.tcpFormat === 'text' ? t('command_add.net_escapes_hint') : undefined}
        error={netIssues.payload && problemText(netIssues.payload)}
        bind:value={form.tcpPayload}
      />
      <SelectField
        label={t('command_add.net_format')}
        options={[
          { value: 'text', label: t('command_add.net_format_text') },
          { value: 'hex', label: t('command_add.net_format_hex') },
        ]}
        bind:value={form.tcpFormat}
      />
    </div>
    <p class="note">
      {t('command_add.net_placeholders_hint', { device: '{device}', command: '{command}' })}
    </p>
  {/if}
  {#if transport === 'ir'}
    <Stepper
      label={t('commands.repeats_label')}
      decrementLabel={t('commands.repeats_less')}
      incrementLabel={t('commands.repeats_more')}
      hint={t(once ? 'commands.repeats_once_hint' : 'commands.repeats_hint')}
      disabled={once}
      min={COMMAND_REPEATS.min}
      max={COMMAND_REPEATS.max}
      bind:value={form.repeats}
    />
    {#if repeating}
      <div class="action-row">
        <span>{t('commands.let_repeat_hint')}</span>
        <Button variant="text" size="small" onclick={letRepeat}>{t('commands.let_repeat')}</Button>
      </div>
    {/if}
    <IrPortsField
      label={t('commands.port_label')}
      {outputs}
      options={portOptions}
      useDevice={t('commands.port_0')}
      remote={remoteIr}
      devicePort={device.controlPort ?? 7}
      value={form.port}
      onchange={(value) => (form.port = value)}
    />
  {/if}
  {#if transport !== 'ha'}
    {@const resolved = effectiveHoldBehavior(
      device,
      command ? { ...command, commandClass: form.commandClass } : null,
    )}
    <div>
      <SectionLabel label={t('commands.hold_class_label')} level={3} />
      <RadioGroup
        label={t('commands.hold_class_label')}
        options={holdClassOptions()}
        bind:value={form.commandClass}
      />
      {#if resolved}
        <p class="note">
          {t(
            resolved.mode === 'auto'
              ? resolved.repeats
                ? 'hold_ui.auto_repeats'
                : 'hold_ui.auto_once'
              : resolved.repeats
                ? 'hold_ui.explicit_repeats'
                : 'hold_ui.explicit_once',
          )}
        </p>
      {/if}
    </div>
  {/if}
  {#if irAlt}
    <p class="note">{t('commands.ir_alt_note', { code: irAlt.code, field: irAlt.field })}</p>
  {/if}
  <div class="action-row">
    <span>
      {t('screen_buttons.icon_name', {
        icon: form.icon ? storedIconName(form.icon) : t('screen_buttons.icon_none'),
      })}
    </span>
    <Button variant="text" size="small" onclick={() => (choosingIcon = !choosingIcon)}>
      {t(choosingIcon ? 'screen_buttons.icon_hide' : 'screen_buttons.icon_choose')}
    </Button>
    {#if form.icon}
      <Button variant="text" size="small" onclick={() => (form.icon = '')}>
        {t('screen_buttons.icon_remove')}
      </Button>
    {/if}
  </div>
  {#if choosingIcon}
    <div {@attach keepEnter}>
      <IconPicker
        label={t('screen_buttons.icon')}
        choices={[]}
        choicesCategory="commands"
        value={form.icon}
        draw={(icon) => deviceIconPaths({ icon, name: '' })}
        onchange={(icon) => {
          form.icon = icon;
          choosingIcon = false;
        }}
        http={iconHttp}
      />
    </div>
  {/if}
  {#if locked}
    <p class="note">{t('commands.locked_hint')}</p>
  {:else if !copying && transport !== 'ir' && transport !== 'bluetooth'}
    <p class="note">{t('commands.test_saved_hint')}</p>
  {/if}
  {#if tested}<p class="note" role="status">{tested}</p>{/if}

  {#snippet actions()}
    {#if command}
      {@const saved = command}
      {#if !locked && !copying}
        <Button variant="text" disabled={busy} onclick={() => (confirming = true)}>
          {t('actions.delete')}
        </Button>
      {/if}
      {#if !copying && canDuplicate(device, saved)}
        <Button variant="text" disabled={busy} onclick={() => void duplicate(saved)}>
          {t('activities.duplicate')}
        </Button>
      {/if}
      {#if irAlt && !copying}
        {@const code = irAlt.code}
        <Button variant="outlined" disabled={busy} onclick={() => testIrAlternative(code)}>
          {t('commands.test_ir_alt')}
        </Button>
      {/if}
      <!-- The Hub sends the others only once saved: a copy of one has nothing to test yet. -->
      {#if !copying || transport === 'ir' || transport === 'bluetooth'}
        <Button variant="outlined" disabled={busy} onclick={() => test(saved)}>
          {t('commands.test')}
        </Button>
      {/if}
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
  .net-row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .net-row > :global(*) {
    flex: 1 1 10rem;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .action-row {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
</style>
