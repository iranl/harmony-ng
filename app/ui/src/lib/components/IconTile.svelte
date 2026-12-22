<script lang="ts">
  import type { Snippet } from 'svelte';

  interface Props {
    icon: Snippet;
    active?: boolean;
    label?: string;
  }

  let { icon, active = false, label }: Props = $props();
</script>

<span
  class="icon-tile"
  data-active={active}
  role={label ? 'img' : undefined}
  aria-label={label}
  aria-hidden={label ? undefined : 'true'}
>
  {@render icon()}
</span>

<style>
  .icon-tile {
    display: inline-grid;
    flex: 0 0 auto;
    place-items: center;
    width: 40px;
    height: 40px;
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
  }

  .icon-tile[data-active='true'] {
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .icon-tile :global(svg) {
    width: 24px;
    height: 24px;
  }
</style>
