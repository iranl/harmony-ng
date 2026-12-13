<script lang="ts" generics="Props extends Record<string, unknown>">
  import type { Component } from 'svelte';
  import { createRouter, setRouterContext, type Router } from '../../lib/router/router.svelte';

  // A screen that needs the router context (a form's unsaved-changes guard) without the shell;
  // a test that drives the router passes its own.
  let {
    screen: Screen,
    props,
    router = createRouter(),
  }: { screen: Component<Props>; props: Props; router?: Router } = $props();
  // svelte-ignore state_referenced_locally
  setRouterContext(router);
</script>

<Screen {...props} />
