<script lang="ts">
  import { getRouter, type ScreenProps } from '../../lib/router/router.svelte';

  let { params }: ScreenProps = $props();
  const router = getRouter();
</script>

<p data-testid="params">{JSON.stringify(params)}</p>
<button type="button" onclick={() => void router.navigate(`/devices/${params['id']}/commands`)}>
  Commands
</button>
