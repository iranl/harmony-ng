<script lang="ts">
  import caret from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import type { Snippet } from 'svelte';
  import { phosphorPaths } from '../icons/phosphor';
  import Icon from './Icon.svelte';

  /**
   * Reference material a page keeps folded (command output, topic lists, examples): a native
   * `<details>`, so the keyboard, screen readers and find-in-page work without script.
   */
  interface Props {
    title: string;
    open?: boolean;
    children: Snippet;
  }

  let { title, open = $bindable(false), children }: Props = $props();

  const caretPaths = phosphorPaths(caret);
</script>

<!-- Bound: a title that changes while it is unfolded must not fold it. -->
<details class="disclosure" bind:open>
  <summary>
    <span class="title">{title}</span>
    <span class="caret"><Icon paths={caretPaths} /></span>
  </summary>
  <div class="body">
    {@render children()}
  </div>
</details>

<style>
  .disclosure {
    margin-top: var(--space-3);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  summary {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: var(--row-min);
    padding: 0 var(--space-4);
    border-radius: var(--radius-card);
    color: var(--text);
    font-size: var(--size-body);
    cursor: pointer;
    list-style: none;
  }

  summary::-webkit-details-marker {
    display: none;
  }

  summary:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .title {
    flex: 1;
  }

  .caret {
    display: inline-flex;
    color: var(--text-variant);
    transition: transform var(--dur-short) var(--ease-standard);
  }

  details[open] .caret {
    transform: rotate(180deg);
  }

  @media (prefers-reduced-motion: reduce) {
    .caret {
      transition: none;
    }
  }

  .body {
    padding: 0 var(--space-4) var(--space-4);
  }
</style>
