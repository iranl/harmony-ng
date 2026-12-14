<script lang="ts">
  import { t } from '../../../lib/i18n/index.svelte';

  /**
   * Where the Hub can be found after a network change ends this page's connection: its new
   * address and its mDNS name as links, or the router's list when neither is known.
   */
  let { addresses }: { addresses: readonly string[] } = $props();
</script>

<div class="way-back">
  {#if addresses.length}
    <p>{t('network.way_back')}</p>
    <ul>
      {#each addresses as address (address)}
        <li><a href={address}>{address}</a></li>
      {/each}
    </ul>
  {:else}
    <p>{t('network.way_back_router')}</p>
  {/if}
</div>

<style>
  .way-back p {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }

  ul {
    margin: var(--space-1) 0 0;
    padding-left: var(--space-5);
    font-size: var(--size-label);
    line-height: 1.6;
    overflow-wrap: anywhere;
  }

  a {
    color: var(--primary);
  }
</style>
