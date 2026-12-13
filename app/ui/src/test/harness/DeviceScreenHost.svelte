<script lang="ts">
  import type { ComponentProps } from 'svelte';
  import DeviceScreen from '../../features/devices/DeviceScreen.svelte';
  import { setTopBarContext, TopBarSlot } from '../../features/shell/top-bar.svelte';
  import TopBar from '../../lib/components/TopBar.svelte';
  import { createRouter, setRouterContext } from '../../lib/router/router.svelte';

  // The device page as the shell shows it: its router at the page's address and its top bar.
  let props: ComponentProps<typeof DeviceScreen> = $props();

  const router = createRouter();
  setRouterContext(router);
  router.start();
  $effect(() => () => router.stop());
  const topBar = new TopBarSlot();
  setTopBarContext(topBar);
</script>

<TopBar
  title={topBar.content?.title ?? 'Device'}
  backLabel="Back"
  onback={() => {}}
  actions={topBar.content?.actions}
  menu={topBar.content?.menu}
/>
<DeviceScreen {...props} />
