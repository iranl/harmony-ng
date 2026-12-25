<script lang="ts">
  import type { ComponentProps } from 'svelte';
  import CommandsStepScreen from '../../features/devices/new/CommandsStepScreen.svelte';
  import type { Router } from '../../lib/router/router.svelte';
  import ShellHost from './ShellHost.svelte';

  // The wizard's Commands step as the shell shows it.
  type Props = ComponentProps<typeof CommandsStepScreen> & { router?: Router };
  let { router, ...props }: Props = $props();
</script>

<ShellHost title="New device" {router}><CommandsStepScreen {...props} /></ShellHost>
