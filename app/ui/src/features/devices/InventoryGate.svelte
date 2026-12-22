<script lang="ts">
  import type { Snippet } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import { errorMessage } from '../../lib/util/errors';

  // The Devices tab's screens show the Hub's list once it was read; until then, why not.
  interface Props {
    inventory: Pick<InventoryStore, 'devices' | 'error' | 'load'>;
    children: Snippet;
  }

  let { inventory, children }: Props = $props();
</script>

{#if inventory.devices === null}
  {#if inventory.error}
    <EmptyState message={t('devices.load_failed', { error: errorMessage(inventory.error) })}>
      {#snippet action()}
        <Button variant="tonal" onclick={() => void inventory.load()}>{t('actions.retry')}</Button>
      {/snippet}
    </EmptyState>
  {:else}
    <p class="loading" role="status">{t('app.loading')}</p>
  {/if}
{:else}
  {#if inventory.error}
    <Banner
      tone="warning"
      message={t('devices.refresh_failed')}
      action={{ label: t('actions.retry'), onclick: () => void inventory.load() }}
    />
  {/if}
  {@render children()}
{/if}

<style>
  .loading {
    margin: 0;
    color: var(--text-variant);
  }
</style>
