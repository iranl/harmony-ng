<script lang="ts">
  import { useTopBar } from '../../features/shell/top-bar.svelte';
  import { getRouter, type ScreenProps } from '../../lib/router/router.svelte';

  let { params }: ScreenProps = $props();
  const router = getRouter();
  let refreshed = $state(0);

  useTopBar(() => ({
    title: `Screen ${params['id']}`,
    actions: [{ id: 'refresh', label: 'Refresh', icon: glyph, onclick: () => (refreshed += 1) }],
  }));
</script>

<p data-testid="params">{JSON.stringify(params)}</p>
<p data-testid="refreshed">{refreshed}</p>
<button type="button" onclick={() => void router.navigate(`/devices/${params['id']}/commands`)}>
  Commands
</button>
<!-- Another tab of this screen, as the device page's tabs move between their two routes. -->
<button
  type="button"
  onclick={() =>
    void router.navigate(`/devices/${params['id']}/commands`, { replace: true, keepFocus: true })}
>
  Commands tab
</button>

{#snippet glyph()}<svg viewBox="0 0 24 24" aria-hidden="true"></svg>{/snippet}
