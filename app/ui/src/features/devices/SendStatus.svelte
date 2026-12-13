<script lang="ts">
  import type { CommandSender } from './command-sender.svelte';

  // The polite line that says which command went out. A screen keeps it outside its lists and
  // tabs, so a press from anywhere (a search result, the top bar's power) is announced.
  let { sender }: { sender: Pick<CommandSender, 'status'> } = $props();
</script>

<p class="status" role="status">{sender.status}</p>

<style>
  .status {
    min-height: 1.5em;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
