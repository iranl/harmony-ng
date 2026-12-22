<script lang="ts">
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import TextField from '@ui/lib/components/TextField.svelte';
  import type { FoundHub } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';

  /**
   * The Hubs on the network, each with its way in: a Harmony-NG Hub is updated over the network, a
   * stock one installed at its address (the installer then asks for USB or the network). Shown once
   * a search has started; the start button below stays for a Hub that did not answer. A Hub the
   * search does not reach (another network or VLAN, issue #803) is updated at an address typed in.
   */
  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const labelId = $props.id();
  const shown = $derived(install.searching || install.hubs !== null);
  const hubs = $derived(install.hubs ?? []);

  let address = $state('');
  /** The text last refused: the error shows until the field changes. */
  let refused = $state<string | null>(null);
  const addressError = $derived(
    refused !== null && refused === address ? ti('start.address_invalid') : undefined,
  );

  /** An IPv4 address or a host name (a fully qualified one may end in a dot): what install_hub.py's
   *  --hub-ip takes. No IPv6 literal: the tools build user@host and http://host/ strings without brackets. */
  const LABEL = '[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?';
  const ADDRESS = new RegExp(`^${LABEL}(?:\\.${LABEL})*\\.?$`);

  function useAddress(event: SubmitEvent): void {
    event.preventDefault();
    const typed = address.trim();
    if (typed.replace(/\.$/, '').length > 253 || !ADDRESS.test(typed)) {
      refused = address;
      return;
    }
    refused = null;
    void install.start(typed);
  }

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
  <form class="address" onsubmit={useAddress}>
    <TextField
      class="field"
      label={ti('start.address')}
      hint={ti('start.address_hint')}
      error={addressError}
      bind:value={address}
      autocomplete="off"
      inputmode="url"
      code
    />
    <Button type="submit" variant="outlined" disabled={!install.canStart || !address.trim()}>
      {ti('start.address_use')}
    </Button>
  </form>
{/if}

<style>
  .search {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
  }

  .address {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-start;
    gap: var(--space-3);
  }

  .address :global(.field) {
    flex: 1 1 16rem;
  }

  p {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
