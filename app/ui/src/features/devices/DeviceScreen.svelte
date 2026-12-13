<script lang="ts">
  import { onMount } from 'svelte';
  import Badge from '../../lib/components/Badge.svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { RouteParams } from '../../lib/router/match';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { Device, Inventory } from '../../lib/services/types';

  interface Props {
    params: RouteParams;
    http?: HubHttpClient;
  }

  let { params, http = appHubHttp }: Props = $props();

  let device = $state<Device | null>(null);
  let loading = $state(true);
  let errorMsg = $state('');

  const devId = $derived(String(params['id'] ?? ''));

  async function load(): Promise<void> {
    loading = true;
    errorMsg = '';
    try {
      const res = await http.get<Inventory>('/api/inventory');
      device = (res?.devices ?? []).find((d) => String(d.id) === devId) ?? null;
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

<div class="device-screen" data-device-id={devId}>
  {#if errorMsg}
    <Banner
      tone="error"
      message={t('errors.generic', { error: errorMsg })}
      action={{ label: t('actions.retry'), onclick: () => void load() }}
    />
  {/if}

  {#if loading}
    <p class="muted">{t('app.loading')}</p>
  {:else if !device}
    <Banner tone="warning" message={t('commands.not_found')} />
  {:else}
    <div class="device-summary">
      <h2 class="subhead">{device.name}</h2>
      {#if device.manufacturer || device.model}
        <p class="muted">{[device.manufacturer, device.model].filter(Boolean).join(' · ')}</p>
      {/if}
    </div>
    <div class="badges">
      <Badge label={device.type} />
      {#each device.transports ?? [] as tr (tr)}
        <Badge label={tr.toUpperCase()} />
      {/each}
    </div>

    <ListGroup label={t('screen.device')}>
      <ListRow
        title={t('commands.open_commands')}
        value={String(Array.isArray(device.commands) ? device.commands.length : 0)}
        href={`#/devices/${encodeURIComponent(devId)}/commands`}
        chevron
      />
    </ListGroup>
  {/if}
</div>

<style>
  .device-screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
  .subhead {
    margin: 0;
    font-size: var(--size-title-lg, 1.25rem);
    font-weight: 600;
  }
  .badges {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }
  .muted {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm);
  }
</style>
