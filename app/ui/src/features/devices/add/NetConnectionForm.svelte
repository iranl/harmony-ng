<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { NetTransport } from '../../../lib/services/net-devices';
  import type { Device, NetConnectionSave } from '../../../lib/services/types';
  import CreatorStatus from './CreatorStatus.svelte';
  import {
    connectionForm,
    connectionProblems,
    connectionSave,
    deviceConnection,
    HTTP_AUTHS,
    problemText,
    secretHint,
    TLS_CHECKS,
    usesCloseDelay,
  } from './net';
  import { CreatorRequest } from './request.svelte';

  /**
   * The connection of an HTTP or TCP device, or of a combined device's (UI_INVENTORY 7.4.08,
   * legacy `#addModeNet`): host, port, timeout, TLS and its check, and for HTTP the headers and
   * credentials; a save, a test of the connection and TLS handshake, and Forget for a pinned key.
   */
  interface Props {
    device: Device;
    transport: NetTransport;
    save: (connection: NetConnectionSave) => Promise<string>;
    test: () => Promise<string>;
    forget: () => Promise<string>;
  }

  let { device, transport, save, test, forget }: Props = $props();

  // The form is filled once: a reload of the list (after a save, or another client's) keeps what
  // is typed. What the Hub holds follows the reloads: a secret saved, or dropped by a new address.
  const held = $derived(deviceConnection(device, transport));
  const stored = untrack(() => held);
  let opened = $state(connectionForm(stored));
  let form = $state(connectionForm(stored));
  let checked = $state(false);
  const request = new CreatorRequest();
  const uid = $props.id();
  const router = getRouter();
  const problems = $derived(checked ? connectionProblems(transport, form, held) : {});
  const passwordHint = $derived(secretHint(form, held, 'password'));
  const tokenHint = $derived(secretHint(form, held, 'token'));
  const isHttp = $derived(transport === 'http');
  guardUnsavedChanges(() => JSON.stringify(form) !== JSON.stringify(opened));

  const checkOptions = $derived(
    TLS_CHECKS.map((value) => ({ value, label: t(`command_add.net_check_${value}`) })),
  );
  const authOptions = $derived(
    HTTP_AUTHS.map((value) => ({ value, label: t(`command_add.net_auth_${value}`) })),
  );

  /** Saves, then runs `then`; the secrets typed are forgotten once the Hub has them. */
  async function store(then?: () => Promise<string>): Promise<void> {
    checked = true;
    if (Object.keys(connectionProblems(transport, form, held)).length > 0) return;
    const sent = connectionSave(transport, form);
    const done = await request.run(async () => {
      const said = await save(sent);
      form.password = form.token = '';
      opened = { ...form };
      if (router.leavePending) router.confirmLeave();
      return then ? then() : said;
    });
    if (done) checked = false;
  }
</script>

<form
  aria-labelledby={`${uid}-title`}
  onsubmit={(event) => {
    event.preventDefault();
    void store();
  }}
>
  <SectionLabel label={t('command_add.net_connection')} id={`${uid}-title`} />
  <TextField
    label={t('command_add.net_host')}
    error={problems.host && problemText(problems.host)}
    autocomplete="off"
    spellcheck="false"
    bind:value={form.host}
  />
  <div class="row">
    <TextField
      label={t('command_add.net_port')}
      type="number"
      min="1"
      max="65535"
      hint={isHttp ? t('command_add.net_port_hint') : undefined}
      error={problems.port && problemText(problems.port)}
      bind:value={form.port}
    />
    <TextField
      label={t('command_add.net_timeout')}
      type="number"
      min="500"
      max="15000"
      step="100"
      error={problems.timeoutMs && problemText(problems.timeoutMs)}
      bind:value={form.timeoutMs}
    />
  </div>
  <SwitchRow label={t('command_add.net_tls')} bind:checked={form.tls} />
  {#if form.tls}
    <SelectField
      label={t('command_add.net_tls_check')}
      options={checkOptions}
      bind:value={form.tlsCheck}
    />
  {/if}
  {#if usesCloseDelay(transport, form)}
    <TextField
      label={t('command_add.net_close_delay')}
      type="number"
      min="0"
      max="1000"
      step="50"
      hint={t('command_add.net_close_delay_hint')}
      error={problems.closeDelayMs && problemText(problems.closeDelayMs)}
      bind:value={form.closeDelayMs}
    />
  {/if}
  {#if isHttp}
    <TextField
      label={t('command_add.net_headers')}
      rows={3}
      code
      hint={t('command_add.net_headers_hint')}
      error={problems.headers && problemText(problems.headers)}
      bind:value={form.headers}
    />
    <SelectField label={t('command_add.net_auth')} options={authOptions} bind:value={form.auth} />
    {#if form.auth === 'basic'}
      <TextField
        label={t('command_add.net_user')}
        autocomplete="off"
        error={problems.user && problemText(problems.user)}
        bind:value={form.user}
      />
      <TextField
        label={t('command_add.net_password')}
        type="password"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        autocomplete="new-password"
        hint={passwordHint && t(passwordHint)}
        error={problems.password && problemText(problems.password)}
        bind:value={form.password}
      />
    {:else if form.auth === 'bearer'}
      <TextField
        label={t('command_add.net_token')}
        type="password"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        autocomplete="new-password"
        hint={tokenHint && t(tokenHint)}
        error={problems.token && problemText(problems.token)}
        bind:value={form.token}
      />
    {/if}
  {/if}
  <CreatorStatus {request} />
  <div class="actions">
    {#if form.tls && form.tlsCheck === 'pin'}
      <Button variant="text" disabled={request.busy} onclick={() => void request.run(forget)}>
        {t('command_add.net_forget_pin')}
      </Button>
    {/if}
    <Button variant="outlined" disabled={request.busy} onclick={() => void store(test)}>
      {t('command_add.net_test_connection')}
    </Button>
    <Button type="submit" loading={request.busy}>{t('command_add.net_save_connection')}</Button>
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
</style>
