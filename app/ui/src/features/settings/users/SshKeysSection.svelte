<script lang="ts">
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import terminalIcon from '@phosphor-icons/core/assets/regular/terminal-window.svg?raw';
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import {
    addSshKey,
    getSshKeys,
    removeSshKey,
    type AccessHttp,
  } from '../../../lib/services/access';
  import type { SshKey, SshKeyList } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { sshKeyProblem, sshKeyRemoveProblem, sshKeyUsable } from './ssh-keys';

  /**
   * The public keys that may log in to the Hub over SSH as root (docs/API.md 11.8, issue #931):
   * an admin who lost SSH access adds a key here. Admin only; adding and removing need sign-in
   * on. The last key, and the last Ed25519 key (the only type the Hub's SSH server takes), stay.
   */
  interface Props {
    http: AccessHttp;
  }

  let { http }: Props = $props();

  const keyPaths = phosphorPaths(terminalIcon);
  const plusPaths = phosphorPaths(plusIcon);

  let list = $state.raw<SshKeyList | null>(null);
  let loadFailed = $state(false);
  let adding = $state(false);
  let text = $state('');
  let showErrors = $state(false);
  let busy = $state(false);
  let failure = $state<string | null>(null);
  let removing = $state<SshKey | null>(null);

  const keyError = $derived(sshKeyProblem(text, list?.keys ?? []));
  const canChange = $derived(list?.auth_enabled === true);

  async function load(): Promise<void> {
    try {
      list = await getSshKeys(http);
      loadFailed = false;
    } catch {
      loadFailed = true;
    }
  }

  onMount(() => void load());

  function title(key: SshKey): string {
    return key.comment || key.type;
  }

  /** The title, with the fingerprint when another key has the same title (same comment). */
  function name(key: SshKey): string {
    const keys = list?.keys ?? [];
    const shared = keys.some((k) => k.fingerprint !== key.fingerprint && title(k) === title(key));
    return shared ? `${title(key)} (${key.fingerprint})` : title(key);
  }

  function details(key: SshKey, keep: MessageKey | null): string {
    return [
      key.comment ? key.type : null,
      key.fingerprint,
      sshKeyUsable(key) ? null : t('ssh_keys.not_for_server'),
      key.options ? t('ssh_keys.has_options') : null,
      canChange && keep ? t(keep) : null,
    ]
      .filter(Boolean)
      .join(' · ');
  }

  function openAdd(): void {
    adding = true;
    text = '';
    showErrors = false;
    failure = null;
  }

  async function add(): Promise<void> {
    showErrors = true;
    if (keyError) return;
    busy = true;
    failure = null;
    try {
      const added = await addSshKey(http, text.trim());
      adding = false;
      appSnackbar().show(t('ssh_keys.added', { name: title(added) }));
      await load();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      busy = false;
    }
  }

  async function remove(): Promise<void> {
    const key = removing;
    removing = null;
    if (!key) return;
    try {
      await removeSshKey(http, key.fingerprint);
      appSnackbar().show(t('ssh_keys.removed', { name: title(key) }));
    } catch (error) {
      appSnackbar().show(t('errors.generic', { error: errorMessage(error) }));
    }
    await load();
  }
</script>

<SectionLabel label={t('ssh_keys.title')} id="ssh-keys-label" />
{#if loadFailed}
  <Banner
    tone="error"
    message={t('ssh_keys.load_failed')}
    action={{ label: t('actions.retry'), onclick: () => void load() }}
  />
{:else if list}
  <p class="note">{t('ssh_keys.intro')}</p>
  {#if !canChange}
    <p class="note">{t('ssh_keys.need_sign_in')}</p>
  {/if}
  <ListGroup labelledby="ssh-keys-label">
    {#each list.keys as key, i (`${i}:${key.fingerprint}`)}
      {@const keep = sshKeyRemoveProblem(list.keys, key)}
      <ListRow title={title(key)} subtitle={details(key, keep)}>
        {#snippet leading()}
          <IconTile>
            {#snippet icon()}<Icon paths={keyPaths} />{/snippet}
          </IconTile>
        {/snippet}
        {#snippet trailing()}
          {#if canChange}
            <Button
              size="small"
              variant="tonal"
              disabled={keep !== null}
              aria-label={t('ssh_keys.remove_named', { name: name(key) })}
              onclick={() => (removing = key)}
            >
              {t('ssh_keys.remove')}
            </Button>
          {/if}
        {/snippet}
      </ListRow>
    {:else}
      <ListRow title={t('ssh_keys.none')} />
    {/each}
    {#if canChange}
      <ListRow title={t('ssh_keys.add')} subtitle={t('ssh_keys.add_detail')} onclick={openAdd}>
        {#snippet leading()}
          <IconTile>
            {#snippet icon()}<Icon paths={plusPaths} />{/snippet}
          </IconTile>
        {/snippet}
      </ListRow>
    {/if}
  </ListGroup>
{/if}

<FormSheet
  open={adding}
  title={t('ssh_keys.add')}
  message={t('ssh_keys.add_message')}
  closeLabel={t('actions.close')}
  submitLabel={t('ssh_keys.add_submit')}
  {busy}
  error={failure}
  onsubmit={() => void add()}
  onclose={() => (adding = false)}
>
  <TextField
    label={t('ssh_keys.key')}
    hint={t('ssh_keys.key_hint')}
    error={showErrors && keyError ? t(keyError) : undefined}
    rows={4}
    code
    bind:value={text}
  />
</FormSheet>

<Dialog
  open={removing !== null}
  destructive
  title={t('ssh_keys.remove_title', {
    name: removing ? `${title(removing)} (${removing.fingerprint})` : '',
  })}
  message={t('ssh_keys.remove_message')}
  confirmLabel={t('ssh_keys.remove')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void remove()}
  oncancel={() => (removing = null)}
/>

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
