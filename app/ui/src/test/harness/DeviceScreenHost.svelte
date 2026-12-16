<script lang="ts">
  import type { ComponentProps } from 'svelte';
  import DeviceScreen from '../../features/devices/DeviceScreen.svelte';
  import ShellHost from './ShellHost.svelte';

  // The device page as the shell shows it.
  let props: ComponentProps<typeof DeviceScreen> = $props();
</script>

<ShellHost title="Device"><DeviceScreen {...props} /></ShellHost>
