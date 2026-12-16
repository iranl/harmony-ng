<script lang="ts">
  import Icon from '../../../lib/components/Icon.svelte';
  import { deviceIconPaths } from '../../../lib/icons/item-icons';
  import type { Snippet } from 'svelte';

  /**
   * The card of a plugin, installed or in the marketplace: its name, a line of facts, the body
   * (paragraphs of class `text` or `meta`), and a row of actions, where a link of class `link`
   * reads as a text button.
   */
  interface Props {
    name: string;
    meta: string;
    /** Next to the name, such as the plugin's state. */
    status?: Snippet;
    children?: Snippet;
    actions: Snippet;
  }

  let { name, meta, status, children, actions }: Props = $props();
  const id = $props.id();
</script>

<article class="card" aria-labelledby={id}>
  <header class="head">
    <Icon paths={deviceIconPaths({ name })} />
    <h3 class="name" {id}>{name}</h3>
    {@render status?.()}
  </header>
  {#if meta}<p class="meta">{meta}</p>{/if}
  {@render children?.()}
  <div class="actions">{@render actions()}</div>
</article>

<style>
  .card {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .head {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .name {
    margin: 0;
    font-size: var(--size-card-title);
    font-weight: 500;
  }

  .card :global(.meta),
  .card :global(.text) {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .card :global(.text) {
    font-size: var(--size-body);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .actions :global(.link) {
    display: inline-flex;
    align-items: center;
    min-height: var(--touch-min);
    padding: 0 var(--space-3);
    color: var(--primary);
    font-size: var(--size-label);
    font-weight: 500;
  }
</style>
