<script lang="ts">
  import type { Snippet } from 'svelte';

  interface Props {
    label?: string;
    id?: string;
    children: Snippet;
  }

  let { label, id, children }: Props = $props();
</script>

<ul class="list-group" role="list" aria-label={label} {id}>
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
