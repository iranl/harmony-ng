<script lang="ts">
  import trashIcon from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { changeRepository, getRepositories, isPluginUrl } from '../../../lib/services/plugins';
  import { errorMessage } from '../../../lib/util/errors';

  /** The repositories the marketplace lists (docs/UI_INVENTORY.md 15.07): add by URL, remove. */
  interface Props {
    http: HubHttpClient;
    canInstall: boolean;
  }

  let { http, canInstall }: Props = $props();

  let repositories = $state.raw<string[] | null>(null);
  let loadFailed = $state(false);
  let url = $state('');
  let urlError = $state<string | undefined>();
  let busy = $state(false);
  let removing = $state<string | null>(null);
  const trashPaths = phosphorPaths(trashIcon);

  onMount(() => {
    getRepositories(http).then(
      // A change answered first gives the newer list: the first read does not replace it.
      (list) => (repositories ??= list),
      () => (loadFailed = repositories === null),
    );
  });

  async function change(action: 'add' | 'remove', target: string): Promise<boolean> {
    busy = true;
    try {
      repositories = await changeRepository(http, action, target);
      appSnackbar().show(t(action === 'add' ? 'plugins.repo_added' : 'plugins.repo_removed'));
      return true;
    } catch (error) {
      appSnackbar().show(t('plugins.repo_failed', { error: errorMessage(error) }));
      return false;
    } finally {
      busy = false;
    }
  }

  async function add(): Promise<void> {
    urlError = isPluginUrl(url.trim()) ? undefined : t('plugins.url_invalid');
    if (!urlError && (await change('add', url.trim()))) url = '';
  }
</script>

<SectionLabel label={t('plugins.repositories')} id="repositories-label" />
{#if loadFailed}
  <p class="note" role="alert">{t('plugins.repos_failed')}</p>
{:else if repositories === null}
  <p class="note" role="status">{t('app.loading')}</p>
{:else if repositories.length === 0}
  <p class="note">{t('plugins.repos_none')}</p>
{:else}
  <ListGroup labelledby="repositories-label">
    {#each repositories as repository (repository)}
      <ListRow title={repository}>
        {#snippet trailing()}
          <IconButton
            variant="ghost"
            aria-label={t('plugins.repo_remove', { url: repository })}
            disabled={busy || !canInstall}
            onclick={() => (removing = repository)}
          >
            {#snippet icon()}<Icon paths={trashPaths} />{/snippet}
          </IconButton>
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
{/if}

<SectionLabel label={t('plugins.repo_add')} />
<form
  class="add"
  novalidate
  onsubmit={(event) => {
    event.preventDefault();
    void add();
  }}
>
  <TextField
    label={t('plugins.repo_url')}
    hint={t('plugins.repo_url_hint')}
    error={urlError}
    type="url"
    bind:value={url}
    disabled={!canInstall}
  />
  <Button type="submit" loading={busy} disabled={!canInstall}>{t('plugins.repo_add')}</Button>
</form>

<Dialog
  open={removing !== null}
  destructive
  title={t('plugins.repo_remove_title')}
  message={removing ?? ''}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => {
    const target = removing;
    removing = null;
    if (target) void change('remove', target);
  }}
  oncancel={() => (removing = null)}
/>

<style>
  .add {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-3);
    max-width: var(--page);
  }

  .add :global(.field) {
    align-self: stretch;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
