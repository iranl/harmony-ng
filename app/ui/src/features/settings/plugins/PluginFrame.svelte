<script lang="ts">
  import type { Snippet } from 'svelte';

  /**
   * The card of a plugin, installed or in the marketplace: its name, a line of facts, the body
   * (paragraphs of class `text` or `meta`), and a row of actions, where a link of class `link`
   * reads as a text button. Cards in one row of a grid share the heights of these parts, so that
   * their switches and buttons line up.
   */
  interface Props {
    name: string;
    meta: string;
    /** Next to the name, such as the plugin's state. */
    status?: Snippet;
    children?: Snippet;
    /** Between the body and the actions, such as a switch. */
    controls?: Snippet;
    /** Given the id of the name, the `context` of a Button whose label does not name the plugin. */
    actions: Snippet<[nameId: string]>;
  }

  let { name, meta, status, children, controls, actions }: Props = $props();
  const id = $props.id();
</script>

<article class="card" class:with-controls={controls} aria-labelledby={id}>
  <div class="part">
    <header class="head">
      <h3 class="name" {id}>{name}</h3>
      {@render status?.()}
    </header>
    {#if meta}<p class="meta">{meta}</p>{/if}
  </div>
  <div class="part">{@render children?.()}</div>
  {@render controls?.()}
  <div class="actions">{@render actions(id)}</div>
</article>

<style>
  /* A browser without subgrid keeps the heights of each card its own. */
  .card {
    display: grid;
    grid-row: span 3;
    grid-template-columns: minmax(0, 1fr);
    grid-template-rows: subgrid;
    align-content: start;
    row-gap: var(--space-2);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .card.with-controls {
    grid-row: span 4;
  }

  .part {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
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
    align-content: start;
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
