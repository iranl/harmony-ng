<!-- The USB link is too slow for a backup: its speed, and what to try. -->
<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import type { LinkSpeed } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';

  interface Props {
    speed: LinkSpeed | null;
  }

  let { speed }: Props = $props();
</script>

{#if speed?.slow}
  <Banner
    tone="warning"
    message={ti('run.slow_link', { rate: Math.min(speed.up_kbps, speed.down_kbps) })}
  />
{/if}
