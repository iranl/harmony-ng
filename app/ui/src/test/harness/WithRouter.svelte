<script lang="ts" generics="P extends Record<string, unknown>">
  import type { Component } from 'svelte';
  import { setRouterContext, type Router } from '../../lib/router/router.svelte';

  // A screen rendered as the app shell renders it, under a router of the test's own.
  let {
    router,
    screen: Screen,
    props,
  }: { router: Router; screen: Component<P>; props: P } = $props();
  // svelte-ignore state_referenced_locally
  setRouterContext(router);
</script>

<Screen {...props} />
