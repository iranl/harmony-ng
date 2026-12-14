<script lang="ts">
  import type { CommandSender } from './command-sender.svelte';

  // The polite line that says which command went out. A screen keeps it outside its lists and
  // tabs, so a press from anywhere (a search result, the top bar's power) is announced.
  interface Props {
    sender: Pick<CommandSender, 'status'>;
    /**
     * On a remote, what the key under the mouse would send (docs/UI_DESIGN.md 7.3). It takes the
     * line's place on screen only: a screen reader is told what was sent, not what is pointed at.
     */
    preview?: string | null;
  }

  let { sender, preview = null }: Props = $props();
</script>

<p class="status">
  {#if preview}<span class="preview">{preview}</span>{/if}
  <span role="status" class:hidden={preview}>{sender.status}</span>
</p>

<style>
  .status {
    min-height: 1.5em;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .preview {
    color: var(--text);
  }

  /* Out of sight, still read: the line keeps announcing what was sent. */
  .hidden {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
</style>
