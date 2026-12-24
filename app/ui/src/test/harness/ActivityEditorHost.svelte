<script lang="ts">
  import type { ComponentProps } from 'svelte';
  import ActivityEditorScreen from '../../features/activities/ActivityEditorScreen.svelte';
  import { setTopBarContext, TopBarSlot } from '../../features/shell/top-bar.svelte';

  // The activity editor under the menu it puts in the shell's top bar.
  let props: ComponentProps<typeof ActivityEditorScreen> = $props();
  const topBar = new TopBarSlot();
  setTopBarContext(topBar);
</script>

{@render topBar.content?.menu?.()}
<ActivityEditorScreen {...props} />
