<script lang="ts">
  import { onDestroy, onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatDate, formatNumber, t } from '../../../lib/i18n/index.svelte';
  import {
    deleteGistBackup,
    getGistStatus,
    GIST_PASSPHRASE_MIN,
    restoreGistBackup,
    runGistBackup,
    saveGistSettings,
    type GistFile,
    type GistSettings,
    type GistStatus,
  } from '../../../lib/services/backup-gist';
  import { HubError, type HubHttpClient } from '../../../lib/services/http';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Encrypted backups to a secret GitHub gist (docs/API.md 9.3, UI_INVENTORY 14.05): the token and
   * the passphrase (kept on the Hub, never shown again), the automatic backup and its schedule,
   * "Back up now", and the list of the backups with restore and delete. A restore opens the
   * backup on the Hub and hands its bundle to the restore form below (`onopened`), which checks
   * it and asks before anything is written.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    onopened: (file: { name: string; text: string }) => void;
    /** How often the status is read while a backup runs (tests: 0). */
    pollMs?: number;
  }

  let { http, onopened, pollMs = 2000 }: Props = $props();

  let status = $state.raw<GistStatus | null>(null);
  /** Firmware without the gist backups (404): the section is not shown. */
  let unsupported = $state(false);
  let failure = $state<string | null>(null);
  let token = $state('');
  let passphrase = $state('');
  let repeat = $state('');
  let label = $state('');
  let saving = $state(false);
  let starting = $state(false);
  let showErrors = $state(false);
  let busyFile = $state<string | null>(null);
  let deleting = $state<GistFile | null>(null);
  let forgetting = $state(false);
  let asking = $state<GistFile | null>(null);
  let otherPassphrase = $state('');
  let timer: ReturnType<typeof setTimeout> | null = null;
  let destroyed = false;

  const ready = $derived(status !== null && status.has_token && status.has_passphrase);
  const files = $derived(status ? [...status.files].sort((a, b) => b.time - a.time) : []);
  const manualFull = $derived(status !== null && status.manual_count >= status.manual_max);
  const passphraseError = $derived(
    !showErrors || passphrase === ''
      ? undefined
      : passphrase.length < GIST_PASSPHRASE_MIN
        ? t('backup_gist.passphrase_short', { min: GIST_PASSPHRASE_MIN })
        : undefined,
  );
  const repeatError = $derived(
    showErrors && passphrase !== '' && repeat !== passphrase
      ? t('backup_gist.passphrase_mismatch')
      : undefined,
  );

  function schedule(next: GistStatus): void {
    if (timer) clearTimeout(timer);
    timer = null;
    if (next.running && pollMs > 0 && !destroyed) timer = setTimeout(() => void load(), pollMs);
  }

  async function load(): Promise<void> {
    try {
      const next = await getGistStatus(http);
      status = next;
      failure = null;
      schedule(next);
    } catch (error) {
      if (error instanceof HubError && error.status === 404) unsupported = true;
      else failure = errorMessage(error);
      // a backup was running: one failed request does not end the polling
      if (!unsupported && status?.running && pollMs > 0 && !destroyed) {
        if (timer) clearTimeout(timer);
        timer = setTimeout(() => void load(), pollMs);
      }
    }
  }

  onMount(() => void load());
  onDestroy(() => {
    destroyed = true;
    if (timer) clearTimeout(timer);
  });

  async function save(settings: GistSettings): Promise<boolean> {
    saving = true;
    try {
      status = await saveGistSettings(http, settings);
      failure = null;
      return true;
    } catch (error) {
      failure = errorMessage(error);
      return false;
    } finally {
      saving = false;
    }
  }

  async function saveCredentials(): Promise<void> {
    showErrors = true;
    if (passphraseError || repeatError || (token.trim() === '' && passphrase === '')) return;
    const settings: GistSettings = {};
    if (token.trim()) settings.token = token.trim();
    if (passphrase) settings.passphrase = passphrase;
    if (await save(settings)) {
      token = passphrase = repeat = '';
      showErrors = false;
    }
  }

  async function backUpNow(): Promise<void> {
    starting = true;
    try {
      await runGistBackup(http, label);
      label = '';
      await load();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      starting = false;
    }
  }

  async function open(file: GistFile, other?: string): Promise<void> {
    busyFile = file.name;
    try {
      const bundle = await restoreGistBackup(http, file.name, other);
      asking = null;
      otherPassphrase = '';
      failure = null;
      onopened({ name: file.name, text: JSON.stringify(bundle, null, 2) });
    } catch (error) {
      // made with another passphrase: ask for that one
      if (error instanceof HubError && error.status === 422) {
        asking = file;
        if (other) failure = t('backup_gist.wrong_passphrase');
      } else {
        failure = errorMessage(error);
      }
    } finally {
      busyFile = null;
    }
  }

  async function remove(): Promise<void> {
    const file = deleting;
    deleting = null;
    if (!file) return;
    busyFile = file.name;
    try {
      await deleteGistBackup(http, file.name);
      await load();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      busyFile = null;
    }
  }

  function fileTitle(file: GistFile): string {
    return file.label || t(file.manual ? 'backup_gist.kind_manual' : 'backup_gist.kind_auto');
  }

  function fileSubtitle(file: GistFile): string {
    const when = formatDate(file.time * 1000, { dateStyle: 'medium', timeStyle: 'short' });
    const size = t('backup_gist.size_kb', {
      size: formatNumber(Math.max(1, Math.round(file.size / 1024))),
    });
    const kind = file.label
      ? `${t(file.manual ? 'backup_gist.kind_manual' : 'backup_gist.kind_auto')} · `
      : '';
    return `${kind}${when} · ${size}`;
  }
</script>

{#if !unsupported}
  <SectionLabel label={t('backup_gist.title')} id="gist-label" />
  <div class="form">
    <p class="intro">{t('backup_gist.intro')}</p>
    {#if failure}
      <Banner tone="error" message={failure} />
    {/if}
    {#if status}
      <TextField
        label={t('backup_gist.token')}
        type="password"
        autocomplete="off"
        spellcheck="false"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        hint={status.has_token
          ? t('backup_gist.token_saved', { account: status.owner || '?' })
          : t('backup_gist.token_hint')}
        bind:value={token}
      />
      <TextField
        label={t('backup_gist.passphrase')}
        type="password"
        autocomplete="new-password"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        hint={status.has_passphrase
          ? t('backup_gist.passphrase_saved')
          : t('backup_gist.passphrase_hint')}
        error={passphraseError}
        bind:value={passphrase}
      />
      {#if passphrase}
        <TextField
          label={t('backup_gist.passphrase_repeat')}
          type="password"
          autocomplete="new-password"
          showPasswordLabel={t('actions.show_password')}
          hidePasswordLabel={t('actions.hide_password')}
          error={repeatError}
          bind:value={repeat}
        />
        {#if status.files.length}
          <Banner tone="warning" message={t('backup_gist.passphrase_change')} />
        {/if}
      {/if}
      <div class="actions">
        <Button
          loading={saving}
          disabled={token.trim() === '' && passphrase === ''}
          onclick={() => void saveCredentials()}
        >
          {t('actions.save')}
        </Button>
      </div>

      <SwitchRow
        label={t('backup_gist.auto')}
        description={t('backup_gist.auto_hint', { keep: status.auto_keep })}
        checked={status.enabled}
        disabled={!ready || saving}
        onchange={(checked) => void save({ enabled: checked })}
      />
      <SelectField
        label={t('backup_gist.schedule')}
        options={[
          { value: 'daily', label: t('backup_gist.daily') },
          { value: 'weekly', label: t('backup_gist.weekly') },
        ]}
        value={status.schedule}
        disabled={!ready || saving}
        onchange={(value) => void save({ schedule: value as 'daily' | 'weekly' })}
      />
      {#if status.last_error}
        <Banner
          tone="warning"
          message={t('backup_gist.last_error', { error: status.last_error })}
        />
      {/if}
      <p class="state" role="status">
        {#if status.running}
          {t('backup_gist.running')}
        {:else if status.last_ok}
          {t('backup_gist.last_ok', {
            when: formatDate(status.last_ok * 1000, { dateStyle: 'medium', timeStyle: 'short' }),
          })}
        {:else}
          {t('backup_gist.none_yet')}
        {/if}
      </p>

      <TextField
        label={t('backup_gist.label')}
        hint={t('backup_gist.manual_count', { used: status.manual_count, max: status.manual_max })}
        maxlength={60}
        disabled={!ready}
        bind:value={label}
      />
      <div class="actions">
        <Button
          variant="tonal"
          loading={starting || status.running}
          disabled={!ready || manualFull}
          onclick={() => void backUpNow()}
        >
          {t('backup_gist.back_up_now')}
        </Button>
      </div>
      {#if manualFull}
        <Banner tone="info" message={t('backup_gist.manual_full', { max: status.manual_max })} />
      {/if}
    {/if}
  </div>

  {#if files.length || status?.html_url}
    <ListGroup labelledby="gist-label">
      {#if status?.html_url}
        <ListRow
          title={t('backup_gist.open_gist')}
          subtitle={status.owner ? `github.com/${status.owner}` : undefined}
          href={status.html_url}
          external
          chevron
        />
      {/if}
      {#each files as file (file.name)}
        <ListRow title={fileTitle(file)} subtitle={fileSubtitle(file)}>
          {#snippet trailing()}
            <div class="row-actions">
              <Button
                size="small"
                variant="tonal"
                loading={busyFile === file.name}
                disabled={busyFile !== null}
                onclick={() => void open(file)}
              >
                {t('backup_gist.restore')}
              </Button>
              <Button
                size="small"
                variant="text"
                disabled={busyFile !== null}
                onclick={() => (deleting = file)}
              >
                {t('actions.delete')}
              </Button>
            </div>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}

  {#if status?.has_token || status?.has_passphrase}
    <div class="form">
      <div class="actions">
        <Button variant="text" disabled={saving} onclick={() => (forgetting = true)}>
          {t('backup_gist.forget')}
        </Button>
      </div>
    </div>
  {/if}
{/if}

<Dialog
  open={deleting !== null}
  destructive
  title={t('backup_gist.delete_title')}
  message={t(files.length === 1 ? 'backup_gist.delete_message_last' : 'backup_gist.delete_message')}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void remove()}
  oncancel={() => (deleting = null)}
/>

<Dialog
  open={forgetting}
  destructive
  title={t('backup_gist.forget_title')}
  message={t('backup_gist.forget_message')}
  confirmLabel={t('backup_gist.forget')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => {
    forgetting = false;
    void save({ forget: true });
  }}
  oncancel={() => (forgetting = false)}
/>

<Dialog
  open={asking !== null}
  title={t('backup_gist.other_passphrase_title')}
  message={t('backup_gist.other_passphrase_message')}
  confirmLabel={t('backup_gist.restore')}
  cancelLabel={t('actions.cancel')}
  confirmDisabled={otherPassphrase.length < GIST_PASSPHRASE_MIN || busyFile !== null}
  onconfirm={() => {
    if (asking) void open(asking, otherPassphrase);
  }}
  oncancel={() => {
    asking = null;
    otherPassphrase = '';
  }}
>
  <TextField
    label={t('backup_gist.passphrase')}
    type="password"
    autocomplete="off"
    showPasswordLabel={t('actions.show_password')}
    hidePasswordLabel={t('actions.hide_password')}
    bind:value={otherPassphrase}
  />
</Dialog>

<style>
  .form {
    display: flex;
    flex-direction: column;
    gap: var(--space-3, 12px);
    padding: 0 var(--space-4, 16px) var(--space-4, 16px);
  }
  .intro,
  .state {
    margin: 0;
    color: var(--color-on-surface-variant);
    font: var(--type-body-medium);
  }
  .actions,
  .row-actions {
    display: flex;
    gap: var(--space-2, 8px);
    flex-wrap: wrap;
    align-items: center;
  }
</style>
