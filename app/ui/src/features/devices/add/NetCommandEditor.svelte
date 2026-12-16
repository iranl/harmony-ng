<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { NetTransport } from '../../../lib/services/net-devices';
  import type { Device } from '../../../lib/services/types';
  import { holdClassOptions, nameKey, type TransportChoice } from '../devices';
  import { nameInSlot } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import {
    HTTP_METHODS,
    netCommandFields,
    netCommandForm,
    netCommandProblems,
    problemText,
    type NetCommandForm,
  } from './net';
  import { CreatorRequest } from './request.svelte';

  /**
   * A new HTTP or TCP command (UI_INVENTORY 7.4.09, legacy `#addModeNet`): an HTTP request
   * (method, path, body, content type, headers) or a TCP payload as text or hex bytes, with the
   * `{device}` and `{command}` placeholders, and how a held key repeats it; saved, or saved and
   * run at once, since the Hub runs only a saved command.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    transport: NetTransport;
    add: (fields: CommandFields) => Promise<string>;
    /** Runs the saved command of that name; resolves to what the status line says. */
    test: (name: string) => Promise<string>;
  }

  let { device, choice, transport, add, test }: Props = $props();

  const EMPTY = netCommandForm();
  let form = $state<NetCommandForm>(netCommandForm());
  let checked = $state(false);
  const request = new CreatorRequest();
  const uid = $props.id();
  const router = getRouter();
  const isHttp = $derived(transport === 'http');
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    if (nameKey(form.name) === '') return 'commands.name_required';
    return nameInSlot(device, choice, form.name) ? 'commands.name_taken' : null;
  });
  const problems = $derived(checked ? netCommandProblems(transport, form) : {});
  guardUnsavedChanges(() => JSON.stringify(form) !== JSON.stringify(EMPTY));

  async function save(andTest: boolean): Promise<void> {
    checked = true;
    if (nameProblem || Object.keys(netCommandProblems(transport, form)).length > 0) return;
    const fields = netCommandFields(transport, form);
    const done = await request.run(async () => {
      const said = await add(fields);
      form = netCommandForm();
      if (router.leavePending) router.confirmLeave();
      return andTest ? test(fields.name) : said;
    });
    if (done) checked = false;
  }
</script>

<form
  aria-labelledby={`${uid}-title`}
  onsubmit={(event) => {
    event.preventDefault();
    void save(false);
  }}
>
  <SectionLabel label={t('command_add.net_command')} id={`${uid}-title`} />
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={form.name}
  />
  {#if isHttp}
    <div class="row">
      <SelectField
        label={t('command_add.net_method')}
        options={HTTP_METHODS.map((method) => ({ value: method, label: method }))}
        bind:value={form.method}
      />
      <TextField
        label={t('command_add.net_path')}
        code
        placeholder="/"
        autocomplete="off"
        error={problems.path && problemText(problems.path)}
        bind:value={form.path}
      />
    </div>
    <TextField
      label={t('command_add.net_body')}
      rows={3}
      code
      error={problems.body && problemText(problems.body)}
      bind:value={form.body}
    />
    <TextField
      label={t('command_add.net_content_type')}
      code
      autocomplete="off"
      error={problems.contentType && problemText(problems.contentType)}
      bind:value={form.contentType}
    />
    <TextField
      label={t('command_add.net_command_headers')}
      rows={2}
      code
      hint={t('command_add.net_headers_hint')}
      error={problems.headers && problemText(problems.headers)}
      bind:value={form.headers}
    />
  {:else}
    <div class="row">
      <TextField
        label={t('command_add.net_payload')}
        code
        autocomplete="off"
        hint={form.format === 'text' ? t('command_add.net_escapes_hint') : undefined}
        error={problems.payload && problemText(problems.payload)}
        bind:value={form.payload}
      />
      <SelectField
        label={t('command_add.net_format')}
        options={[
          { value: 'text', label: t('command_add.net_format_text') },
          { value: 'hex', label: t('command_add.net_format_hex') },
        ]}
        bind:value={form.format}
      />
    </div>
  {/if}
  <p class="note">
    {t('command_add.net_placeholders_hint', { device: '{device}', command: '{command}' })}
  </p>
  <div>
    <SectionLabel label={t('commands.hold_class_label')} level={3} />
    <RadioGroup
      label={t('commands.hold_class_label')}
      options={holdClassOptions()}
      bind:value={form.commandClass}
    />
  </div>
  <CreatorStatus {request} />
  <div class="actions">
    <Button variant="outlined" disabled={request.busy} onclick={() => void save(true)}>
      {t('command_add.net_save_test')}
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

  .row,
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .row > :global(*) {
    flex: 1 1 10rem;
  }

  .actions {
    justify-content: flex-end;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
