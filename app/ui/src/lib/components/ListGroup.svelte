<script lang="ts">
  import type { Snippet } from 'svelte';

  interface Props {
    /** The list's name when no visible label names it. */
    label?: string;
    /** The id of the visible SectionLabel above the list; it then names the list. */
    labelledby?: string;
    id?: string;
    children: Snippet;
  }

  let { label, labelledby, id, children }: Props = $props();
</script>

<ul
  class="list-group"
  role="list"
  aria-label={labelledby ? undefined : label}
  aria-labelledby={labelledby}
  {id}
>
  {@render children()}
</ul>

<style>
  .list-group {
    display: flex;
    flex-direction: column;
    margin: 0;
    padding: 0;
    border-radius: var(--radius-card);
    background: var(--card);
    list-style: none;
  }
</style>
