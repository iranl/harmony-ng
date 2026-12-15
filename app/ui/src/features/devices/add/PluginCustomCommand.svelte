<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import { cleanCode } from '../command-codes';
  import { commandForm, missingPlugin, typedCodeProblem } from '../command-form';
  import { nameKey, type TransportChoice } from '../devices';
  import { nameInSlot } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * A plugin command of any action (UI_INVENTORY 7.4.11, legacy `#addModePluginCustom`):
   * `PLUGIN:<id>:<action>`, or the action alone for the plugin of the transport; saved, or saved
   * and sent, since the Hub sends only a saved command.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    plugin: string;
    add: (fields: CommandFields) => Promise<string>;
    /** Sends the saved command of that name; resolves to what the status line says. */
    test: (name: string) => Promise<string>;
  }

  let { device, choice, plugin, add, test }: Props = $props();

  const NOTHING = commandForm({ name: '' });
  let name = $state('');
  let code = $state('');
  let checked = $state(false);
  const request = new CreatorRequest();
  const router = getRouter();
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    if (nameKey(name) === '') return 'commands.name_required';
    return nameInSlot(device, choice, name) ? 'commands.name_taken' : null;
  });
  const codeProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    const form = commandForm({ name, raw: cleanCode(code) });
    return typedCodeProblem('plugin', form) ?? missingPlugin(device, 'plugin', form, NOTHING);
  });
  guardUnsavedChanges(() => name.trim() !== '' || code.trim() !== '');

  /** The code as the Hub reads it: an action alone goes to the transport's plugin. */
  const fullCode = (action: string) =>
    /^PLUGIN:/i.test(action) ? action : `PLUGIN:${plugin}:${action}`;

  async function save(andTest: boolean): Promise<void> {
    checked = true;
    if (nameProblem || codeProblem) return;
    const fields = { name: name.trim(), raw: fullCode(cleanCode(code)) };
    const done = await request.run(async () => {
      const said = await add(fields);
      name = code = '';
      if (router.leavePending) router.confirmLeave();
      return andTest ? test(fields.name) : said;
    });
    if (done) checked = false;
  }
</script>

<form
  onsubmit={(event) => {
    event.preventDefault();
    void save(false);
  }}
>
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={name}
  />
  <TextField
    label={t('commands.code_plugin')}
    hint={t('commands.code_hint_plugin')}
    error={codeProblem ? t(codeProblem) : undefined}
    code
    autocomplete="off"
    bind:value={code}
  />
  <CreatorStatus {request} />
  <div class="actions">
    <Button variant="outlined" disabled={request.busy} onclick={() => void save(true)}>
      {t('command_add.save_test')}
    </Button>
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
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
