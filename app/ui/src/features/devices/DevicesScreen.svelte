<script lang="ts">
  import { onMount } from 'svelte';
  import Badge from '../../lib/components/Badge.svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { RouteParams } from '../../lib/router/match';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { Device, Inventory } from '../../lib/services/types';

  interface Props {
    params?: RouteParams;
    http?: HubHttpClient;
  }

  let { http = appHubHttp }: Props = $props();

  let devices = $state<Device[]>([]);
  let loading = $state(true);
  let errorMsg = $state('');

  async function load(): Promise<void> {
    loading = true;
    errorMsg = '';
    try {
      const res = await http.get<Inventory>('/api/inventory');
      devices = Array.isArray(res?.devices) ? res.devices : [];
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      loading = false;
    }
  }

  onMount(() => {
    void load();
  });
</script>

<div class="devices-page">
  <ScreenTitle title={t('nav.devices')} />

  {#if errorMsg}
    <Banner
      tone="error"
      message={t('errors.generic', { error: errorMsg })}
      action={{ label: t('actions.retry'), onclick: () => void load() }}
    />
  {/if}

  {#if loading}
    <p class="muted">{t('app.loading')}</p>
  {:else if devices.length > 0}
    <ListGroup label={t('nav.devices')}>
      {#each devices as dev (dev.id)}
        <ListRow
          title={dev.name}
          subtitle={[dev.manufacturer, dev.model].filter(Boolean).join(' · ') || dev.type}
          href={`#/devices/${encodeURIComponent(String(dev.id))}`}
          chevron
        >
          {#snippet trailing()}
            <Badge label={dev.type} />
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {:else}
    <p class="muted">{t('commands.empty')}</p>
  {/if}
</div>

<style>
  .devices-page {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
  .muted {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm);
  }
</style>
