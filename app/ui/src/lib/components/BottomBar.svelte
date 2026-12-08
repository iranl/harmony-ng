<script module lang="ts">
  import type { Snippet } from 'svelte';

  export interface NavigationItem {
    readonly id: string;
    readonly label: string;
    readonly href: string;
    readonly icon: Snippet;
  }
</script>

<script lang="ts">
  let {
    items,
    selectedId,
    ariaLabel,
  }: {
    items: readonly NavigationItem[];
    selectedId: string;
    ariaLabel: string;
  } = $props();
</script>

<nav class="bottom-bar" aria-label={ariaLabel}>
  {#each items as item (item.id)}
    <a
      class="bottom-bar__item"
      href={item.href}
      aria-current={item.id === selectedId ? 'page' : undefined}
    >
      <span class="bottom-bar__icon" aria-hidden="true">{@render item.icon()}</span>
      <span class="bottom-bar__label">{item.label}</span>
    </a>
  {/each}
</nav>

<style>
  .bottom-bar {
    position: sticky;
    bottom: 0;
    z-index: 1;
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    align-items: center;
    min-height: var(--nav-bar-height);
    padding: var(--space-2) var(--space-1) calc(var(--space-2) + env(safe-area-inset-bottom, 0px));
    background: var(--nav);
    border-top: 1px solid var(--divider);
  }

  .bottom-bar__item {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 2px;
    min-width: 0;
    min-height: var(--touch-min);
    margin: 0 var(--space-1);
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-full);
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

  .bottom-bar__item[aria-current='page'] {
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .bottom-bar__icon {
    display: inline-flex;
    width: 24px;
    height: 24px;
  }

  .bottom-bar__icon :global(svg) {
    width: 100%;
    height: 100%;
  }

  /* Labels wrap instead of being cut ("Fernbedienung", "Afstandsbediening"): two lines, broken
     with the page language's hyphenation, and clamped only as a last resort. */
  .bottom-bar__label {
    display: -webkit-box;
    max-width: 100%;
    overflow: hidden;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    hyphens: auto;
    overflow-wrap: anywhere;
    text-align: center;
    line-height: 1.2;
  }

  .bottom-bar__item:focus-visible {
    outline: 2px solid var(--primary);
    outline-offset: 2px;
    box-shadow: 0 0 0 2px var(--canvas);
  }

  @media (prefers-reduced-motion: reduce) {
    .bottom-bar__item {
      transition: none;
    }
  }
</style>
