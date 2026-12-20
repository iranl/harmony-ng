<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import type { Install } from '../lib/install.svelte';
  import { errorText } from '../lib/messages';

  /** How the last run stopped, on the screen it went back to. */
  interface Props {
    install: Install;
    /** That the install was stopped, in the screen's words. */
    message: string;
  }

  let { install, message }: Props = $props();

  const stopReason = $derived(install.stopReason ? errorText(install.stopReason) : null);
</script>

{#if install.stopped}
  <!-- What the installer said when it stopped: its hint can say not to restart the device. -->
  {#if stopReason}
    <Banner tone="warning" message={stopReason.message} />
    {#if stopReason.hint}
      <p class="hint">{stopReason.hint}</p>
    {/if}
  {/if}
  <Banner {message} />
{/if}

<style>
  .hint {
    margin: 0;
    font-size: var(--size-body);
    line-height: 1.5;
  }
</style>
