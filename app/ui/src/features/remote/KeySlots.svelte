<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { KeySnippet } from './Dpad.svelte';
  import type { RemoteKey } from './keys';
  import type { Slot } from './web-edit';

  /** Rows of slots, each with a key or empty: those of a section, or the places below the arrows. */
  interface Props {
    section: Slot['section'];
    keys: readonly (RemoteKey | null)[];
    /** The slots of a row, on every window, so that an empty slot stays where it was left. */
    columns: number;
    key: KeySnippet;
    /** An empty slot; nothing when left out. */
    empty?: Snippet<[place: Slot]>;
  }

  let { section, keys, columns, key, empty }: Props = $props();
</script>

<div class="slots" style:--columns={columns}>
  {#each keys as shown, slot (slot)}
    {@const place: Slot = { kind: 'slot', section, slot }}
    {#if shown}{@render key(shown, undefined, place)}{:else if empty}{@render empty(
        place,
      )}{:else}<span></span>{/if}
  {/each}
</div>

<style>
  .slots {
    display: grid;
    grid-template-columns: repeat(var(--columns), minmax(0, 1fr));
    gap: var(--space-2);
  }
</style>
