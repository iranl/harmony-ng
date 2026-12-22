<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import { cleanCode } from '../command-codes';
  import { nameKey, type TransportChoice } from '../devices';
  import { nameInSlot } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import IrPasteList from './IrPasteList.svelte';
  import { pastedCode, pasteProblem } from './paste';
  import { CreatorRequest } from './request.svelte';

  /**
   * A command from a pasted code (UI_INVENTORY 7.4.04, legacy `#addModePaste`): Pronto hex, a raw
   * code, a keycode or timings, sent once to try it (blast) and saved under a name; or a list of
   * them, one command per line (`IrPasteList`).
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    test: (code: string) => Promise<string>;
    add: (fields: CommandFields) => Promise<string>;
    addAll: (fields: readonly CommandFields[]) => Promise<string>;
  }

  let { device, choice, test, add, addAll }: Props = $props();

  let what = $state('one');

  let name = $state('');
  let text = $state('');
  let checked = $state(false);
  let tried = $state(false);
  const request = new CreatorRequest();
  const router = getRouter();
  const code = $derived(pastedCode(text));
  // Timings are turned into a raw code: what goes out is shown.
  const converted = $derived(code !== '' && code !== cleanCode(text));
  const codeProblem = $derived(checked || tried ? pasteProblem(text) : null);
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    if (nameKey(name) === '') return 'commands.name_required';
    return nameInSlot(device, choice, name) ? 'commands.name_taken' : null;
  });
  guardUnsavedChanges(() => name.trim() !== '' || text.trim() !== '');

  function blast(): void {
    tried = true;
    if (code) void request.run(() => test(code));
  }

  async function save(): Promise<void> {
    checked = true;
    if (nameProblem || codeProblem || !code) return;
    if (await request.run(() => add({ name: name.trim(), raw: code }))) {
      name = text = '';
      checked = tried = false;
      if (router.leavePending) router.confirmLeave();
    }
  }
</script>

<SelectField
  label={t('command_add.paste_what')}
  options={[
    { value: 'one', label: t('command_add.paste_one') },
    { value: 'list', label: t('command_add.paste_list') },
  ]}
  bind:value={what}
/>
<!-- Both stay drawn, hidden in turn: what is typed in one survives a look at the other. -->
<div class="list" hidden={what !== 'list'}>
  <IrPasteList {device} {choice} {test} {addAll} />
</div>
<form
  hidden={what !== 'one'}
  onsubmit={(event) => {
    event.preventDefault();
    void save();
  }}
>
  <TextField
    label={t('command_add.paste_code')}
    rows={4}
    code
    placeholder="0000 006D 0022 0002 0157 00AC 0015 0016 …"
    hint={t('command_add.paste_hint')}
    error={codeProblem ? t(codeProblem) : undefined}
    bind:value={text}
  />
  {#if converted}
    <CodeBlock label={t('command_add.paste_sent_as')} text={code} />
  {/if}
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={name}
  />
  <CreatorStatus {request} />
  <div class="actions">
    <Button variant="outlined" disabled={request.busy} onclick={blast}>
      {t('commands.test')}
    </Button>
    <Button type="submit" loading={request.busy}>{t('actions.save')}</Button>
  </div>
</form>

<style>
  form,
  .list {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  [hidden] {
    display: none;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
