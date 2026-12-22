<script lang="ts">
  import type { ComponentProps } from 'svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { setScreenStatus, type ScreenStatus } from '../../lib/components/screen-status';

  /** A screen title under a shell that shares `shared`, as the app shell does. */
  let { shared, ...title }: ComponentProps<typeof ScreenTitle> & { shared: ScreenStatus | null } =
    $props();

  setScreenStatus(() => shared);
</script>

<ScreenTitle {...title} />
