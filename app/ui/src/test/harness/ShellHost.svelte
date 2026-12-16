<script lang="ts">
  import type { Snippet } from 'svelte';
  import { setTopBarContext, TopBarSlot } from '../../features/shell/top-bar.svelte';
  import TopBar from '../../lib/components/TopBar.svelte';
  import { createRouter, setRouterContext, type Router } from '../../lib/router/router.svelte';

  // A screen as the shell shows it: its router (the test's, else its own) at the page's address
  // and its top bar, titled `title` until the screen gives one.
  interface Props {
    title: string;
    router?: Router;
    children: Snippet;
  }
  let { title, router: given, children }: Props = $props();

  // The host keeps the router it starts with.
  // svelte-ignore state_referenced_locally
  const router = given ?? createRouter();
  setRouterContext(router);
  router.start();
  $effect(() => () => router.stop());
  const topBar = new TopBarSlot();
  setTopBarContext(topBar);
</script>

<TopBar
  title={topBar.content?.title ?? title}
  backLabel="Back"
  onback={() => {}}
  actions={topBar.content?.actions}
  menu={topBar.content?.menu}
/>
{@render children()}
