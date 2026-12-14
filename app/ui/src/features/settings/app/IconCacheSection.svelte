<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { HubError } from '../../../lib/services/http';
  import { appIconCache, type IconCache } from '../../../lib/services/icon-cache.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The icon pack kept on this device (docs/UI_INVENTORY.md 16.20): how many icons, a sync from
   * the Hub's archive with its progress, and Clear.
   */
  interface Props {
    cache?: Pick<IconCache, 'count' | 'sync' | 'load' | 'syncFromHub' | 'clear'>;
    /** The Hub is out of reach: nothing to sync from. */
    disabled?: boolean;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let { cache = appIconCache(), disabled = false, snackbar = appSnackbar() }: Props = $props();

  let failure = $state('');

  onMount(() => {
    cache.load().catch((error: unknown) => {
      failure = t('icon_cache.unavailable', { error: errorMessage(error) });
    });
  });

  async function sync(): Promise<void> {
    failure = '';
    try {
      snackbar.show(t('icon_cache.synced', { count: await cache.syncFromHub() }));
    } catch (error) {
      failure =
        error instanceof HubError && error.status === 404
          ? t('icon_cache.no_archive')
          : t('icon_cache.sync_failed', { error: errorMessage(error) });
    }
  }

  async function clear(): Promise<void> {
    failure = '';
    try {
      await cache.clear();
      snackbar.show(t('icon_cache.cleared'));
    } catch (error) {
      failure = t('icon_cache.unavailable', { error: errorMessage(error) });
    }
  }

  const summary = $derived.by(() => {
    if (cache.count === null) return t('app.loading');
    if (cache.count === 0) return t('icon_cache.none');
    return t('icon_cache.kept', { count: cache.count });
  });
</script>

<SectionLabel label={t('icon_cache.title')} id="icon-cache-label" />
<ListGroup labelledby="icon-cache-label">
  <ListRow title={t('icon_cache.on_device')} subtitle={summary} />
</ListGroup>

{#if cache.sync}
  <div class="progress" role="status">
    {#if cache.sync.phase === 'download'}
      <Progress label={t('icon_cache.downloading')} />
      <p>{t('icon_cache.downloading')}</p>
    {:else}
      <Progress
        variant="stepped"
        label={t('icon_cache.storing')}
        value={cache.sync.done}
        max={cache.sync.total}
      />
      <p>{t('icon_cache.storing_count', { done: cache.sync.done, total: cache.sync.total })}</p>
    {/if}
  </div>
{/if}
{#if failure}<p class="error" role="alert">{failure}</p>{/if}

<div class="actions">
  <Button
    variant="text"
    disabled={cache.sync !== null || !cache.count}
    onclick={() => void clear()}
  >
    {t('icon_cache.clear')}
  </Button>
  <Button variant="tonal" disabled={disabled || cache.sync !== null} onclick={() => void sync()}>
    {t('icon_cache.sync')}
  </Button>
</div>

<style>
  .progress p,
  .error {
    margin: var(--space-2) 0 0;
    font-size: var(--size-label);
  }

  .progress {
    margin-top: var(--space-2);
  }

  .progress p {
    color: var(--text-variant);
  }

  .error {
    color: var(--error);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-2);
  }
</style>
