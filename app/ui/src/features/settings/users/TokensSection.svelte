<script lang="ts">
  import keyIcon from '@phosphor-icons/core/assets/regular/key.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import { copyText } from '../../../lib/components/clipboard';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatDate, t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import {
    createAccessToken,
    getAccessTokens,
    revokeAccessToken,
    type AccessHttp,
  } from '../../../lib/services/access';
  import type { AccessToken, UserRole } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { tokenNameProblem } from './credentials';
  import { roleKey, roleOptions } from './roles';

  /**
   * Personal access tokens (docs/UI_INVENTORY.md 16.12, docs/API.md 11.3): every token for an
   * admin, with its owner; the account's own for a `user`, whose tokens always have its role. The
   * token itself is shown once, right after it is made: the Hub keeps only a hash.
   */
  interface Props {
    http: AccessHttp;
    /** The role of the account signed in. */
    role: UserRole;
  }

  let { http, role }: Props = $props();

  const keyPaths = phosphorPaths(keyIcon);
  const plusPaths = phosphorPaths(plusIcon);

  let tokens = $state.raw<AccessToken[] | null>(null);
  let loadFailed = $state(false);
  let creating = $state(false);
  let name = $state('');
  let tokenRole = $state<UserRole>('user');
  let showErrors = $state(false);
  let busy = $state(false);
  let failure = $state<string | null>(null);
  /** The token just made: shown until its sheet is closed, never again. */
  let created = $state<string | null>(null);
  let copyFailed = $state(false);
  let revoking = $state<AccessToken | null>(null);

  const nameError = $derived(tokenNameProblem(name));

  async function load(): Promise<void> {
    try {
      tokens = await getAccessTokens(http);
      loadFailed = false;
    } catch {
      loadFailed = true;
    }
  }

  onMount(() => void load());

  function details(token: AccessToken): string {
    const date = (seconds: number) => formatDate(seconds * 1000, { dateStyle: 'medium' });
    return [
      t(roleKey(token.role)),
      role === 'admin' && token.owner ? t('tokens.owner', { name: token.owner }) : null,
      token.created_at ? t('tokens.created', { date: date(token.created_at) }) : null,
      token.last_used_at
        ? t('tokens.last_used', { date: date(token.last_used_at) })
        : t('tokens.never_used'),
    ]
      .filter(Boolean)
      .join(' · ');
  }

  function openCreate(): void {
    creating = true;
    name = '';
    tokenRole = 'user';
    showErrors = false;
    failure = null;
  }

  async function create(): Promise<void> {
    showErrors = true;
    if (nameError) return;
    busy = true;
    failure = null;
    try {
      // The `user` role has no choice: `tokenRole` stays `user`, the only role the Hub gives it.
      const made = await createAccessToken(http, name.trim(), tokenRole);
      creating = false;
      copyFailed = false;
      created = made.token;
      await load();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      busy = false;
    }
  }

  async function copy(): Promise<void> {
    if (await copyText(created ?? '')) {
      appSnackbar().show(t('tokens.copied'));
      created = null;
    } else {
      // The sheet stays open: the token cannot be shown again.
      copyFailed = true;
    }
  }

  async function revoke(): Promise<void> {
    const token = revoking;
    revoking = null;
    if (!token) return;
    try {
      await revokeAccessToken(http, token.id);
      appSnackbar().show(t('tokens.revoked', { name: token.name }));
    } catch (error) {
      appSnackbar().show(t('errors.generic', { error: errorMessage(error) }));
    }
    await load();
  }
</script>

<SectionLabel label={t('tokens.title')} id="tokens-label" />
{#if loadFailed}
  <Banner
    tone="error"
    message={t('tokens.load_failed')}
    action={{ label: t('actions.retry'), onclick: () => void load() }}
  />
{:else if tokens}
  <ListGroup labelledby="tokens-label">
    {#each tokens as token (token.id)}
      <ListRow title={token.name} subtitle={details(token)}>
        {#snippet leading()}
          <IconTile>
            {#snippet icon()}<Icon paths={keyPaths} />{/snippet}
          </IconTile>
        {/snippet}
        {#snippet trailing()}
          <Button
            size="small"
            variant="tonal"
            aria-label={t('tokens.revoke_named', { name: token.name })}
            onclick={() => (revoking = token)}
          >
            {t('tokens.revoke')}
          </Button>
        {/snippet}
      </ListRow>
    {/each}
    <ListRow title={t('tokens.create')} subtitle={t('tokens.create_detail')} onclick={openCreate}>
      {#snippet leading()}
        <IconTile>
          {#snippet icon()}<Icon paths={plusPaths} />{/snippet}
        </IconTile>
      {/snippet}
    </ListRow>
  </ListGroup>
{/if}

<FormSheet
  open={creating}
  title={t('tokens.create')}
  closeLabel={t('actions.close')}
  submitLabel={t('tokens.create_submit')}
  {busy}
  error={failure}
  onsubmit={() => void create()}
  onclose={() => (creating = false)}
>
  <TextField
    label={t('tokens.name')}
    hint={t('tokens.name_hint')}
    error={showErrors && nameError ? t(nameError) : undefined}
    bind:value={name}
  />
  {#if role === 'admin'}
    <RadioGroup
      label={t('users.role')}
      options={roleOptions()}
      value={tokenRole}
      onchange={(value) => (tokenRole = value as UserRole)}
    />
  {/if}
</FormSheet>

<Sheet
  open={created !== null}
  title={t('tokens.created_title')}
  closeLabel={t('actions.close')}
  onclose={() => (created = null)}
>
  <div class="created">
    <p class="note">{t('tokens.copy_now')}</p>
    <TextField label={t('tokens.token')} value={created ?? ''} readonly spellcheck="false" />
    {#if copyFailed}
      <p class="note" role="alert">{t('tokens.copy_by_hand')}</p>
    {/if}
    <Button onclick={() => void copy()}>{t('tokens.copy')}</Button>
  </div>
</Sheet>

<Dialog
  open={revoking !== null}
  destructive
  title={t('tokens.revoke_title', { name: revoking?.name ?? '' })}
  message={t('tokens.revoke_message')}
  confirmLabel={t('tokens.revoke')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void revoke()}
  oncancel={() => (revoking = null)}
/>

<style>
  .created {
    display: flex;
    flex-direction: column;
    align-items: stretch;
    gap: var(--space-4);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
