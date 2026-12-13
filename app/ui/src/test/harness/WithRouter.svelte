<script lang="ts" generics="Props extends Record<string, unknown>">
  import type { Component } from 'svelte';
  import { createRouter, setRouterContext } from '../../lib/router/router.svelte';

  // A screen that needs the router context (a form's unsaved-changes guard) without the shell.
  let { screen: Screen, props }: { screen: Component<Props>; props: Props } = $props();
  setRouterContext(createRouter());
</script>

<Screen {...props} />
