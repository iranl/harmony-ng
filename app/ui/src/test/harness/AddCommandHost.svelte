<script lang="ts">
  import type { ComponentProps } from 'svelte';
  import AddCommandScreen from '../../features/devices/add/AddCommandScreen.svelte';
  import type { Router } from '../../lib/router/router.svelte';
  import ShellHost from './ShellHost.svelte';

  // The command creators as the shell shows them.
  type Props = ComponentProps<typeof AddCommandScreen> & { router?: Router };
  let { router, ...props }: Props = $props();
</script>

<ShellHost title="Add a command" {router}><AddCommandScreen {...props} /></ShellHost>
