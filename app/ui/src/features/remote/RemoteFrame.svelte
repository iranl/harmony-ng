<script lang="ts">
  import type { Snippet } from 'svelte';

  /**
   * Where the parts of a remote stand (docs/UI_DESIGN.md 7.3): the block over the grid, or beside
   * it where the window has the room.
   */
  interface Props {
    wide: boolean;
    /** Left out when hidden: the grid takes its place. */
    block?: Snippet;
    /** The grid, and what follows it. */
    children: Snippet;
  }

  let { wide, block, children }: Props = $props();
</script>

<div class="room">
  <div class="frame" class:wide class:beside={wide && block}>
    {#if block}<div class="part">{@render block()}</div>{/if}
    <div class="part">{@render children()}</div>
  </div>
</div>

<style>
  .room {
    container-type: inline-size;
  }

  .frame,
  .part {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .frame {
    max-width: 440px;
    margin-inline: auto;
  }

  /* Large text takes the room of the second column: the grid is then under the block. */
  @container (min-width: 40rem) {
    .frame.wide {
      max-width: none;
    }

    .frame.beside {
      display: grid;
      grid-template-columns: minmax(0, 20rem) minmax(0, 1fr);
      align-items: start;
      gap: var(--space-6);
    }
  }
</style>
