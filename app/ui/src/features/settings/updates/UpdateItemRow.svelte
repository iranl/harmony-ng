<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import { formatDate, t } from '../../../lib/i18n/index.svelte';
  import type { OtaView } from '../../../lib/services/rf-status';
  import type { UpdateItem } from '../../update/updates-plan';
  import { openReleasePage } from '../../update/offer';
  import type { ItemResult } from '../../update/updates.svelte';
  import { otaMessage } from '../remotes/ota-message';
  import { remoteName } from '../remotes/slot-summary';

  /**
   * One update on the Updates screen: the item, its versions and its state, with its own Update
   * while nothing else runs (docs/UI_DESIGN.md 10.2, Updates in order).
   */
  interface Props {
    item: UpdateItem;
    iconPaths: readonly string[];
    hubName: string;
    progress: 'running' | 'waiting' | ItemResult | null;
    /** The RF update, whichever slot it is for. */
    ota: OtaView;
    /** Another update runs: this one cannot start. */
    busy: boolean;
    onupdate: () => void;
  }

  let { item, iconPaths, hubName, progress, ota, busy, onupdate }: Props = $props();

  const name = $derived.by(() => {
    switch (item.kind) {
      case 'hub':
        return hubName;
      case 'remote':
        return t('updates.remote_name', { name: remoteName(item.slot), slot: item.slot.slot });
      case 'plugin':
        return item.entry.name ?? item.entry.id;
    }
  });

  const versions = $derived(
    item.current && item.available !== item.current
      ? `${item.current} → ${item.available}`
      : item.available,
  );

  /** Its button tries again: this update failed, now or before the Hub went back from it. */
  const retry = $derived.by(() => {
    const failed = typeof progress === 'object' && progress?.kind === 'failed';
    if (item.state.kind === 'ready') return failed;
    const rolledBack = item.state.kind === 'skipped' && item.state.reason === 'rolled_back';
    return rolledBack && (failed || progress === null);
  });

  const sending = $derived(
    progress === 'running' && item.kind === 'remote' && ota.slot === item.slot.slot,
  );

  const state = $derived.by(() => {
    if (progress === 'running') {
      if (sending) return otaMessage(ota);
      return t(item.kind === 'hub' ? 'update.installing' : 'updates.installing');
    }
    if (progress === 'waiting') return t('updates.waiting');
    if (progress?.kind === 'failed') return progress.message;
    if (item.state.kind === 'locked') return t('updates.after_hub');
    if (item.state.kind === 'skipped') return t(`updates.skipped_${item.state.reason}`);
    if (item.kind === 'plugin' && item.rebuild) return t('updates.rebuild');
    return t('updates.available');
  });
</script>

{#if progress !== null && typeof progress === 'object' && progress.kind === 'done'}
  <ListRow
    title={name}
    subtitle={t('updates.done_at', {
      version: progress.version,
      time: formatDate(progress.at, { timeStyle: 'short' }),
    })}
  >
    {#snippet leading()}
      <IconTile>{#snippet icon()}<Icon paths={iconPaths} />{/snippet}</IconTile>
    {/snippet}
  </ListRow>
{:else}
  <ListRow title={name} subtitle={`${versions} · ${state}`} disabled={item.state.kind === 'locked'}>
    {#snippet leading()}
      <IconTile active={progress === 'running'}>
        {#snippet icon()}<Icon paths={iconPaths} />{/snippet}
      </IconTile>
    {/snippet}
    {#snippet trailing()}
      {#if item.kind === 'hub' && item.offer.kind !== 'repair' && item.offer.releaseUrl}
        {@const url = item.offer.releaseUrl}
        <Button size="small" variant="tonal" onclick={() => openReleasePage(url)}>
          {t('update.release_page')}
        </Button>
      {:else if item.state.kind === 'ready' && progress === null}
        <Button size="small" disabled={busy} onclick={onupdate}>
          {t(item.kind === 'plugin' && item.rebuild ? 'updates.rebuild_action' : 'updates.update')}
        </Button>
      {:else if retry}
        <Button size="small" variant="tonal" disabled={busy} onclick={onupdate}>
          {t('actions.retry')}
        </Button>
      {/if}
    {/snippet}
  </ListRow>
  {#if sending && ota.phase === 'sending'}
    <li class="meter">
      <Progress
        label={t('rf.update_progress', { slot: ota.slot })}
        variant="stepped"
        value={ota.sentChunks}
        max={Math.max(1, ota.totalChunks)}
      />
    </li>
  {/if}
{/if}

<style>
  .meter {
    padding: 0 var(--space-4) var(--space-3);
    list-style: none;
  }
</style>
