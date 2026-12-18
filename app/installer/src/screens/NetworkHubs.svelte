<script lang="ts">
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import type { FoundHub } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';

  /**
   * The Hubs on the network, each with its way in: a Harmony-NG Hub is updated over the network, a
   * stock one installed at its address (the installer then asks for USB or the network). Shown once
   * a search has started; the start button below stays for a Hub that did not answer.
   */
  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const labelId = $props.id();
  const shown = $derived(install.searching || install.hubs !== null);
  const hubs = $derived(install.hubs ?? []);

  function details(hub: FoundHub): string {
    const params = { address: hub.address, version: hub.version ?? '' };
    if (hub.kind === 'ng') {
      return ti(hub.version ? 'start.hub_ng_version' : 'start.hub_ng', params);
    }
    return ti(hub.version ? 'start.hub_stock_version' : 'start.hub_stock', params);
  }
</script>

{#if shown}
  <SectionLabel id={labelId} label={ti('start.network')} />
  {#if hubs.length > 0}
    <ListGroup labelledby={labelId}>
      {#each hubs as hub (hub.address)}
        <ListRow title={hub.name} subtitle={details(hub)}>
          {#snippet trailing()}
            <Button
              variant={hub.kind === 'ng' ? 'filled' : 'outlined'}
              size="small"
              aria-label={ti(hub.kind === 'ng' ? 'start.update_hub' : 'start.install_hub', {
                name: hub.name,
              })}
              disabled={!install.canStart}
              onclick={() => void install.start(hub.address)}
            >
              {ti(hub.kind === 'ng' ? 'start.update' : 'start.install')}
            </Button>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}
  <div class="search">
    <p role="status">
      {#if install.searching}
        {ti('start.searching')}
      {:else if hubs.length === 0}
        {ti('start.none_found')}
      {/if}
    </p>
    <Button
      variant="text"
      loading={install.searching}
      disabled={install.searching}
      onclick={() => void install.discover()}
    >
      {ti('start.search_again')}
    </Button>
  </div>
{/if}

<style>
  .search {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
  }

  p {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
