<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { NavigationItem } from './BottomBar.svelte';
  import Icon from './Icon.svelte';

  let {
    items,
    selectedId,
    ariaLabel,
    mark,
    header,
  }: {
    items: readonly NavigationItem[];
    selectedId: string;
    ariaLabel: string;
    mark?: Snippet;
    /** Between the mark and the items. */
    header?: Snippet;
  } = $props();
</script>

<nav class="nav-rail" aria-label={ariaLabel}>
  {#if mark}
    <div class="nav-rail__mark" aria-hidden="true">{@render mark()}</div>
  {/if}
  {#if header}
    <div class="nav-rail__header">{@render header()}</div>
  {/if}
  <div class="nav-rail__items">
    {#each items as item (item.id)}
      <a
        class="nav-rail__item"
        href={item.href}
        aria-current={item.id === selectedId ? 'page' : undefined}
      >
        <span class="nav-rail__icon" aria-hidden="true">
          <Icon paths={item.id === selectedId ? item.icon.fill : item.icon.regular} />
        </span>
        <span class="nav-rail__label">{item.label}</span>
      </a>
    {/each}
  </div>
</nav>

<style>
  .nav-rail {
    position: sticky;
    top: 0;
    display: flex;
    /* Grows with the text size (5.5rem is 88 px at 100%), so the labels keep their room at 200%. */
    flex: 0 0 max(var(--nav-rail-width), 5.5rem);
    flex-direction: column;
    align-items: center;
    width: max(var(--nav-rail-width), 5.5rem);
    height: 100dvh;
    padding: calc(var(--space-4) + env(safe-area-inset-top, 0px)) var(--space-2)
      calc(var(--space-4) + env(safe-area-inset-bottom, 0px));
    background: var(--nav);
    border-right: 1px solid var(--divider);
  }

  .nav-rail__mark {
    display: flex;
    align-items: center;
    justify-content: center;
    width: 40px;
    height: 40px;
    margin-bottom: var(--space-6);
    color: var(--primary);
  }

  .nav-rail__mark :global(svg) {
    width: 100%;
    height: 100%;
  }

  .nav-rail__header {
    display: flex;
    justify-content: center;
    width: 100%;
    margin: calc(-1 * var(--space-4)) 0 var(--space-4);
  }

  .nav-rail__items {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    width: 100%;
  }

  .nav-rail__item {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 2px;
    min-width: 0;
    min-height: var(--touch-min);
    padding: var(--space-1) 2px;
    border-radius: var(--radius-key);
    color: var(--text-variant);
    font-family: var(--font-sans);
    font-size: var(--size-caption);
    font-weight: 500;
    line-height: 1.2;
    text-align: center;
    text-decoration: none;
    transition:
      background-color var(--dur-short) var(--ease-standard),
      color var(--dur-short) var(--ease-standard);
  }

  .nav-rail__item[aria-current='page'] {
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .nav-rail__icon {
    display: inline-flex;
    width: 24px;
    height: 24px;
  }

  .nav-rail__icon :global(svg) {
    width: 100%;
    height: 100%;
  }

  /* Labels wrap instead of being cut ("Fernbedienung", "Afstandsbediening"), broken with the
     page language's hyphenation. No line clamp: at 200% text they need more lines, and the item
     grows with them (design section 4: nothing is clipped). */
  .nav-rail__label {
    display: block;
    max-width: 100%;
    hyphens: auto;
    overflow-wrap: anywhere;
    text-align: center;
    line-height: 1.2;
  }

  .nav-rail__item:focus-visible {
    outline: 2px solid var(--primary);
    outline-offset: 2px;
    box-shadow: 0 0 0 2px var(--canvas);
  }

  @media (prefers-reduced-motion: reduce) {
    .nav-rail__item {
      transition: none;
    }
  }
</style>
