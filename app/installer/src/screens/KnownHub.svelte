<script lang="ts">
  import Button from '@ui/lib/components/Button.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';

  /**
   * The address the next run is given, with a way to forget it. It may never have answered (a
   * mistyped address): the texts promise nothing until the Hub answers there.
   */
  interface Props {
    install: Install;
  }

  let { install }: Props = $props();
</script>

{#if install.hubAddress}
  <div class="hub">
    <div class="text">
      <p class="address">{ti('hub.address', { address: install.hubAddress })}</p>
      <p class="resume">{ti('hub.resume')}</p>
    </div>
    <Button variant="text" onclick={() => install.forgetHub()}>{ti('hub.forget')}</Button>
  </div>
{/if}

<style>
  .hub {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
  }

  .text {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    min-width: 0;
  }

  p {
    margin: 0;
    overflow-wrap: anywhere;
  }

  .address {
    font-size: var(--size-body);
    font-weight: 500;
  }

  .resume {
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
