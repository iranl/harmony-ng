<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { btHostKeys, type BtHub } from '../../../lib/services/bluetooth';
  import type { CommandFields } from '../../../lib/services/commands';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { Device } from '../../../lib/services/types';
  import { deviceHost } from '../../remote/bt-keys';
  import BtModifierChips from '../BtModifierChips.svelte';
  import { cleanCode } from '../command-codes';
  import { commandForm, typedCodeProblem } from '../command-form';
  import { nameKey, sendsByCode, type TransportChoice } from '../devices';
  import {
    btScriptErrorMessage,
    btScriptOfCode,
    BtMacroRun,
    DEFAULT_GAP_MS,
    macroOutcomeMessage,
    parseBtScript,
    type BtMacroStep,
  } from '../tools/bt-macro.svelte';
  import { nameInSlot } from './add-command';
  import { BT_SUGGESTIONS } from './bt-keys';
  import CreatorStatus from './CreatorStatus.svelte';
  import Suggestions from './Suggestions.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * A Bluetooth command of any HID usage, PS3 code, key name or script (UI_INVENTORY 7.4.06,
   * legacy `#addModeBtCustom`): `HID:<page>:<usage>` or `BT:SCRIPT:`, started from a suggestion,
   * tried on the host and saved. A script is tried from here, a step at a time as the macro
   * studio runs it (legacy `runBtScript`), so it works with a Hub that does not run scripts.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    /** The socket a script's steps go out on. */
    hub: BtHub;
    /** Tries a code that is not a script. */
    test: (code: string) => Promise<string>;
    add: (fields: CommandFields) => Promise<string>;
  }

  let { device, choice, hub, test, add }: Props = $props();

  const REFERENCE =
    'https://github.com/Harmony-NG/harmony-ng/blob/main/docs/BLUETOOTH_HID_CODES.md';

  let name = $state('');
  let code = $state('');
  // What is wrong shows once a test or a save was asked for, and goes as it is put right.
  let checked = $state(false);
  const request = new CreatorRequest();
  const router = getRouter();
  // The script as it is saved, on one line: Test runs what the Hub stores.
  const script = $derived(btScriptOfCode(cleanCode(code)));
  const steps = $derived(script === undefined ? undefined : parseBtScript(script));
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    if (nameKey(name) === '') return 'commands.name_required';
    return nameInSlot(device, choice, name) ? 'commands.name_taken' : null;
  });
  const codeProblem = $derived.by((): string | null => {
    if (!checked) return null;
    const problem = typedCodeProblem('bluetooth', commandForm({ name, raw: cleanCode(code) }));
    if (problem) return t(problem);
    return steps && !Array.isArray(steps) ? btScriptErrorMessage(steps) : null;
  });

  // One run for the form's life: leaving it stops the run.
  // svelte-ignore state_referenced_locally
  const run = new BtMacroRun(hub);
  $effect(() => () => run.stop());
  guardUnsavedChanges(() => name.trim() !== '' || code.trim() !== '');

  function suggest(picked: string): void {
    const suggestion = BT_SUGGESTIONS.find((key) => key.name === picked);
    if (!suggestion) return;
    name = suggestion.name;
    code = suggestion.code;
  }

  function tryCode(): void {
    checked = true;
    if (codeProblem) return;
    const parsed = Array.isArray(steps) ? steps : undefined;
    void request.run(() => (parsed ? runScript(parsed) : test(cleanCode(code))));
  }

  /**
   * Runs a script on the device's host; a run that did not end well, also on a step the host
   * cannot take, fails with why.
   */
  async function runScript(parsed: readonly BtMacroStep[]): Promise<string> {
    await run.start(parsed, DEFAULT_GAP_MS, deviceHost(device));
    const said = run.outcome ? macroOutcomeMessage(run.outcome, device.name) : '';
    if (run.outcome?.kind === 'done' || run.outcome?.kind === 'stopped') return said;
    throw new Error(said);
  }

  async function save(): Promise<void> {
    checked = true;
    if (nameProblem || codeProblem) return;
    if (await request.run(() => add({ name: name.trim(), raw: cleanCode(code) }))) {
      name = code = '';
      checked = false;
      // Leaving was asked for while the save ran: nothing is unsaved any more.
      if (router.leavePending) router.confirmLeave();
    }
  }
</script>

<form
  onsubmit={(event) => {
    event.preventDefault();
    void save();
  }}
>
  <Suggestions
    label={t('command_add.suggestions')}
    names={BT_SUGGESTIONS.map((key) => key.name)}
    onpick={suggest}
  />
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={name}
  />
  <TextField
    label={t('command_add.bt_code')}
    hint={script === undefined ? t('command_add.bt_code_hint') : t('command_add.bt_script_hint')}
    error={codeProblem ?? undefined}
    code
    autocomplete="off"
    bind:value={code}
  />
  {#if script === undefined && !sendsByCode(device)}
    <BtModifierChips
      {code}
      hostKeys={btHostKeys(hub.btStatus, deviceHost(device))}
      onchange={(next) => (code = next)}
    />
  {/if}
  <a class="reference" href={REFERENCE} target="_blank" rel="noopener noreferrer">
    {t('command_add.bt_reference')}
  </a>
  <CreatorStatus {request} />
  <div class="actions">
    {#if run.running}
      <Button variant="tonal" onclick={() => run.stop()}>{t('bt_tool.stop')}</Button>
    {:else}
      <Button variant="outlined" disabled={request.busy} onclick={tryCode}>
        {t('commands.test')}
      </Button>
    {/if}
    <Button type="submit" loading={request.busy}>{t('actions.save')}</Button>
  </div>
</form>

<style>
  form {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .actions {
    justify-content: flex-end;
  }

  .reference {
    color: var(--primary);
    font-size: var(--size-subtitle);
  }
</style>
