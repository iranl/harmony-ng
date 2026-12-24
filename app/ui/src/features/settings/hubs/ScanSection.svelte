<script lang="ts">
  import hubIcon from '@phosphor-icons/core/assets/regular/hard-drive.svg?raw';
  import { onDestroy, onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { FoundHub, HubScan } from '../../../lib/services/hub-scan.svelte';
  import type { SavedHub } from '../../../lib/services/hubs.svelte';

  /**
   * The network scan (docs/UI_INVENTORY.md 17.02): progress and Cancel while it runs, then the
   * Hubs found, each with Add. Nothing is saved until the user adds one.
   */
  interface Props {
    saved: readonly SavedHub[];
    /** Starts at once, as the first run does (17.05). */
    auto?: boolean;
    scan: HubScan;
    onadd: (hub: FoundHub) => void;
  }

  let { saved, auto = false, scan, onadd }: Props = $props();

  const hubPaths = phosphorPaths(hubIcon);

  // The page's own address and the saved Hubs' tell which subnets are this network.
  function start(): void {
    const hosts = [
      globalThis.location?.hostname ?? '',
      ...saved.map((hub) => new URL(hub.url).hostname),
    ];
    void scan.start(hosts);
  }

  onMount(() => {
    if (auto) start();
  });
  onDestroy(() => scan.cancel());

  const savedUrls = $derived(new Set(saved.map((hub) => hub.url)));
  const done = $derived(scan.started && !scan.running);
</script>

<SectionLabel label={t('scan.title')} id="scan-label" />
{#if scan.running}
  <div class="progress">
    <div class="bar">
      {#if scan.total}
        <Progress
          label={t('scan.progress_label')}
          variant="stepped"
          value={scan.checked}
          max={scan.total}
        />
      {:else}
        <!-- The wrapped app finds the Hubs: no address count to show. -->
        <Progress label={t('scan.progress_label')} />
      {/if}
    </div>
    <p class="status" role="status">
      {scan.total
        ? t('scan.progress', {
            checked: formatNumber(scan.checked),
            total: formatNumber(scan.total),
            count: scan.found.length,
          })
        : t('scan.searching')}
    </p>
    <Button variant="outlined" onclick={() => scan.cancel()}>{t('actions.cancel')}</Button>
  </div>
{:else}
  <div class="progress">
    {#if scan.cancelled}
      <p class="status" role="status">{t('scan.cancelled')}</p>
    {:else if done && scan.found.length === 0}
      <p class="status" role="status">{t('scan.none')}</p>
    {/if}
    <Button variant="tonal" onclick={start}>{t(done ? 'scan.again' : 'scan.start')}</Button>
  </div>
{/if}

{#if scan.found.length}
  <ListGroup labelledby="scan-label">
    {#each scan.found as hub (hub.url)}
      <ListRow
        title={hub.name ?? hub.host}
        subtitle={[hub.name ? hub.host : null, hub.version].filter(Boolean).join(' · ')}
      >
        {#snippet leading()}
          <IconTile>
            {#snippet icon()}<Icon paths={hubPaths} />{/snippet}
          </IconTile>
        {/snippet}
        {#snippet trailing()}
          {#if savedUrls.has(hub.url)}
            <span class="saved">{t('scan.saved')}</span>
          {:else}
            <Button
              size="small"
              variant="tonal"
              aria-label={t('scan.add_named', { name: hub.name ?? hub.host })}
              onclick={() => onadd(hub)}
            >
              {t('scan.add')}
            </Button>
          {/if}
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
{/if}

<style>
  .progress {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-3);
    margin-bottom: var(--space-3);
  }

  .bar {
    align-self: stretch;
  }

  .status,
  .saved {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
